#include "msid/Finder.h"
#include "msid/RestGet.h"

#include "msid/Net.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace msid {

namespace {

uint32_t net24 (const std::string& ip)
{
    in_addr a {};
    if (inet_pton (AF_INET, ip.c_str(), &a) != 1)
        return 0;
    return ntohl (a.s_addr) & 0xFFFFFF00u;
}

std::string ipOf (uint32_t hostOrder)
{
    in_addr a {};
    a.s_addr = htonl (hostOrder);
    char buf[INET_ADDRSTRLEN] {};
    inet_ntop (AF_INET, &a, buf, sizeof buf);
    return buf;
}

/// Which of these hosts accept a TCP connection on port within connectMs (all at once).
std::vector<std::string> openHosts (const std::vector<std::string>& hosts, int port, int connectMs)
{
    net::startup();
    std::vector<net::Socket> fds (hosts.size(), net::kNone);
    std::vector<size_t> waiting;   // hosts whose connect is under way
    for (size_t i = 0; i < hosts.size(); ++i)
    {
        sockaddr_in a {};
        a.sin_family = AF_INET;
        a.sin_port = htons ((uint16_t) port);
        if (inet_pton (AF_INET, hosts[i].c_str(), &a.sin_addr) != 1)
            continue;
        auto s = net::open (SOCK_STREAM);
        if (s == net::kNone)
            continue;
        fds[i] = s;
        net::setNonBlocking (s, true);
        if (net::connect (s, (sockaddr*) &a, sizeof a) == 0 || net::connectPending (net::lastError()))
            waiting.push_back (i);
    }
    std::vector<std::string> open;
    auto t0 = std::chrono::steady_clock::now();
    // wait on the clock, not on poll(): refused connections return at once. Only the sockets
    // still waiting go to poll() (Winsock's WSAPoll has no "skip this entry").
    while (! waiting.empty())
    {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now() - t0).count();
        if (elapsed >= connectMs)
            break;
        std::vector<net::PollFd> pfd (waiting.size());
        for (size_t k = 0; k < waiting.size(); ++k)
        {
            pfd[k] = {};
            pfd[k].fd = net::sys (fds[waiting[k]]);
            pfd[k].events = POLLOUT;
        }
        if (net::poll (pfd.data(), pfd.size(), (int) (connectMs - elapsed)) <= 0)
            continue;
        std::vector<size_t> still;
        for (size_t k = 0; k < waiting.size(); ++k)
        {
            auto i = waiting[k];
            if (pfd[k].revents == 0)
                still.push_back (i);
            else if (net::pendingError (fds[i]) == 0 && (pfd[k].revents & POLLOUT))
                open.push_back (hosts[i]);
        }
        waiting.swap (still);
    }
    for (auto s : fds)
        net::close (s);
    return open;
}

} // namespace

bool parseUltimateInfo (const std::string& body, FoundDevice& d)
{
    d.product = jsonString (body, "product");
    d.hostname = jsonString (body, "hostname");
    d.firmware = jsonString (body, "firmware_version");
    return d.product.find ("Ultimate") != std::string::npos;
}

std::string localAddress()
{
    // a UDP "connect" picks the outgoing interface without sending anything
    auto s = net::open (SOCK_DGRAM);
    if (s == net::kNone)
        return {};
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons (80);
    inet_pton (AF_INET, "8.8.8.8", &a.sin_addr);
    std::string ip;
    if (net::connect (s, (sockaddr*) &a, sizeof a) == 0)
    {
        sockaddr_in me {};
        socklen_t len = sizeof me;
        if (getsockname (net::sys (s), (sockaddr*) &me, &len) == 0)
            ip = ipOf (ntohl (me.sin_addr.s_addr));
    }
    net::close (s);
    return ip == "0.0.0.0" ? std::string() : ip;
}

std::vector<FoundDevice> findUltimates (const FindOptions& o, const std::function<void (int)>& progress,
                                        const std::atomic<bool>* cancel)
{
    auto cancelled = [cancel] { return cancel != nullptr && cancel->load(); };
    std::vector<std::string> hosts = o.hosts;
    if (hosts.empty())
    {
        std::vector<uint32_t> nets;
        if (auto me = net24 (localAddress()))
            nets.push_back (me);
        if (auto other = net24 (o.alsoNear); other && (nets.empty() || other != nets[0]))   // ("near" is a Windows macro)
            nets.push_back (other);
        for (auto n : nets)
            for (uint32_t h = 1; h <= 254; ++h)
                hosts.push_back (ipOf (n | h));
    }
    std::vector<FoundDevice> found;
    size_t step = (size_t) std::max (1, o.batch);
    for (size_t first = 0; first < hosts.size() && ! cancelled(); first += step)
    {
        std::vector<std::string> batch (hosts.begin() + (long) first, hosts.begin() + (long) std::min (hosts.size(), first + step));
        for (auto& ip : openHosts (batch, o.port, o.connectMs))
        {
            if (cancelled())
                break;
            std::string body;
            FoundDevice d;
            d.ip = ip;
            int status = httpGet (ip, o.port, o.password, "/v1/info", body);
            if (status == 200 && parseUltimateInfo (body, d))
                found.push_back (d);
            else if (status == 403)
            {
                d.locked = true;
                d.product = "Password protected";
                found.push_back (d);
            }
        }
        if (progress)
            progress ((int) (std::min (hosts.size(), first + step) * 100 / hosts.size()));
    }
    return found;
}

} // namespace msid
