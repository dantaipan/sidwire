#include "msid/HttpTransport.h"

#include "msid/Net.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace msid {

namespace {

using net::Socket;

struct SocketError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

sockaddr_in resolve (const std::string& host, int port)
{
    sockaddr_in a;
    if (! net::resolve (host, port, a))
        throw SocketError ("cannot resolve " + host);
    return a;
}

Socket newSocket()
{
    auto fd = net::open (SOCK_STREAM);
    if (fd == net::kNone)
        throw SocketError ("socket: " + net::lastErrorText());
    net::setNoDelay (fd);
    return fd;
}

bool waitFd (Socket fd, bool forWrite, double seconds)
{
    net::PollFd p {};
    p.fd = net::sys (fd);
    p.events = forWrite ? POLLOUT : POLLIN;
    return net::poll (&p, 1, (int) (std::max (0.0, seconds) * 1000.0)) > 0;
}

void sendAll (Socket fd, const std::string& s)
{
    size_t off = 0;
    while (off < s.size())
    {
        auto n = net::send (fd, s.data() + off, s.size() - off);
        if (n <= 0)
            throw SocketError ("send: " + net::lastErrorText());
        off += (size_t) n;
    }
}

/// Returns (status, body). Throws SocketError on EOF / timeout.
std::pair<int, std::string> readResponse (Socket fd)
{
    std::string buf;
    char tmp[4096];
    size_t headEnd;
    while ((headEnd = buf.find ("\r\n\r\n")) == std::string::npos)
    {
        auto n = net::recv (fd, tmp, sizeof tmp);
        if (n <= 0)
            throw SocketError (n == 0 ? "connection closed before response headers"
                                      : "recv: " + net::lastErrorText());
        buf.append (tmp, (size_t) n);
    }
    std::string head = buf.substr (0, headEnd), body = buf.substr (headEnd + 4);
    int status = 0;
    if (std::sscanf (head.c_str(), "HTTP/%*s %d", &status) != 1)
        throw SocketError ("bad status line");
    long length = -1;
    std::string lower = head;
    std::transform (lower.begin(), lower.end(), lower.begin(), [] (unsigned char c) { return (char) std::tolower (c); });
    if (auto p = lower.find ("\r\ncontent-length:"); p != std::string::npos)
        length = std::strtol (lower.c_str() + p + 17, nullptr, 10);
    while (length < 0 || (long) body.size() < length)
    {
        auto n = net::recv (fd, tmp, sizeof tmp);
        if (n <= 0)
            break;
        body.append (tmp, (size_t) n);
    }
    return { status, body };
}

/// True if the JSON body has a non-empty "errors" array.
std::string apiErrors (const std::string& body)
{
    auto p = body.find ("\"errors\"");
    if (p == std::string::npos)
        return {};
    auto lb = body.find ('[', p);
    if (lb == std::string::npos)
        return {};
    auto q = body.find_first_not_of (" \t\r\n", lb + 1);
    if (q == std::string::npos || body[q] == ']')
        return {};
    auto rb = body.find (']', lb);
    return body.substr (lb, rb == std::string::npos ? std::string::npos : rb - lb + 1);
}

} // namespace

HttpTransport::HttpTransport (std::string h, Options opts) : host (std::move (h)), o (std::move (opts))
{
    if (o.preconnect)
        startConnect();
}

HttpTransport::~HttpTransport() { close(); }

void HttpTransport::close() { dropSpare(); }

void HttpTransport::dropSpare()
{
    if (spareFd >= 0)
    {
        net::close (spareFd);
        spareFd = -1;
    }
}

void HttpTransport::startConnect()
{
    dropSpare();
    sockaddr_in addr;
    try { addr = resolve (host, o.port); } catch (...) { return; }
    Socket fd;
    try { fd = newSocket(); } catch (...) { return; }
    net::setNonBlocking (fd, true);
    if (net::connect (fd, (sockaddr*) &addr, sizeof addr) != 0 && ! net::connectPending (net::lastError()))
    {
        net::close (fd);
        return;
    }
    spareFd = fd;
    spareTime = std::chrono::steady_clock::now();
}

std::intptr_t HttpTransport::connectBlocking()
{
    auto addr = resolve (host, o.port);
    auto fd = newSocket();
    net::setNonBlocking (fd, true);
    if (net::connect (fd, (sockaddr*) &addr, sizeof addr) != 0)
    {
        auto e = net::lastError();
        if (! net::connectPending (e))
        {
            net::close (fd);
            throw SocketError ("connect: " + net::errorText (e));
        }
    }
    bool ready = waitFd (fd, true, o.connectTimeout);
    int err = ready ? net::pendingError (fd) : 0;
    if (! ready || err != 0)
    {
        net::close (fd);
        throw SocketError (err ? "connect: " + net::errorText (err) : std::string ("connect timed out"));
    }
    net::setNonBlocking (fd, false);
    net::setTimeouts (fd, o.timeout);
    return fd;
}

std::intptr_t HttpTransport::takeSocket()
{
    if (spareFd >= 0)
    {
        auto fd = std::exchange (spareFd, (std::intptr_t) -1);
        double age = std::chrono::duration<double> (std::chrono::steady_clock::now() - spareTime).count();
        if (age <= o.maxIdle)
        {
            if (waitFd (fd, true, std::max (0.0, o.connectTimeout - age))
                && net::pendingError (fd) == 0
                && ! waitFd (fd, false, 0.0))   // readable now would mean the server closed it
            {
                net::setNonBlocking (fd, false);
                net::setTimeouts (fd, o.timeout);
                ++spareHits;
                return fd;
            }
        }
        net::close (fd);
        ++spareMisses;
    }
    return connectBlocking();
}

void HttpTransport::request (uint16_t address, const uint8_t* data, size_t len)
{
    static const char* hex = "0123456789ABCDEF";
    std::string payload;
    payload.reserve (len * 2);
    for (size_t i = 0; i < len; ++i)
    {
        payload += hex[data[i] >> 4];
        payload += hex[data[i] & 0xF];
    }
    char addr[8];
    std::snprintf (addr, sizeof addr, "%04X", address);
    std::string req = "PUT /v1/machine:writemem?address=" + std::string (addr) + "&data=" + payload
                    + " HTTP/1.1\r\nHost: " + host + "\r\n"
                    + (o.password.empty() ? "" : "X-Password: " + o.password + "\r\n")
                    + "Content-Length: 0\r\n\r\n";
    auto fd = takeSocket();
    std::pair<int, std::string> resp;
    try
    {
        sendAll (fd, req);
        resp = readResponse (fd);
    }
    catch (...)
    {
        net::close (fd);
        if (o.preconnect)
            startConnect();
        throw;
    }
    net::close (fd);
    if (o.preconnect)
        startConnect();
    auto [status, body] = resp;
    if (status == 403)
        throw TransportError ("403 Forbidden: wrong or missing network password");
    if (status != 200)
        throw TransportError ("HTTP " + std::to_string (status) + ": " + body.substr (0, 200));
    if (auto e = apiErrors (body); ! e.empty())
        throw TransportError ("API errors: " + e);
}

void HttpTransport::write (uint16_t address, const std::vector<uint8_t>& data)
{
    for (size_t i = 0; i < data.size(); i += kMaxWrite)
        writeOne ((uint16_t) (address + i), data.data() + i, std::min (kMaxWrite, data.size() - i));
}

void HttpTransport::writeOne (uint16_t address, const uint8_t* data, size_t len)
{
    std::string last;
    for (int attempt = 0; attempt <= o.retries; ++attempt)
    {
        auto t0 = std::chrono::steady_clock::now();
        try
        {
            request (address, data, len);
            double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
            std::lock_guard g (latMutex);
            lat.push_back (ms);
            if (lat.size() > 2000)
                lat.pop_front();
            return;
        }
        catch (const TransportError&)
        {
            throw;
        }
        catch (const std::exception& e)   // socket errors: writes are idempotent, retry
        {
            last = e.what();
            ++errors;
            dropSpare();
        }
    }
    char addr[8];
    std::snprintf (addr, sizeof addr, "%04X", address);
    throw TransportError ("write $" + std::string (addr) + " failed after "
                          + std::to_string (o.retries + 1) + " attempts: " + last);
}

std::vector<double> HttpTransport::latenciesMs() const
{
    std::lock_guard g (latMutex);
    return { lat.begin(), lat.end() };
}

double HttpTransport::medianLatencyMs (size_t n) const
{
    std::vector<double> v;
    {
        std::lock_guard g (latMutex);
        auto start = lat.size() > n ? lat.end() - (long) n : lat.begin();
        v.assign (start, lat.end());
    }
    if (v.empty())
        return 0.0;
    std::sort (v.begin(), v.end());
    return v[v.size() / 2];
}

} // namespace msid
