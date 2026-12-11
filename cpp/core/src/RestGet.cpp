#include "msid/RestGet.h"

#include "msid/Net.h"

#include <cstdlib>

namespace msid {

int httpGet (const std::string& host, int port, const std::string& password, const std::string& path,
             std::string& body)
{
    sockaddr_in addr;
    if (! net::resolve (host, port, addr))
        return 0;
    auto s = net::open (SOCK_STREAM);
    if (s == net::kNone)
        return 0;
    net::setTimeouts (s, 2.0);
    if (net::connect (s, (sockaddr*) &addr, sizeof addr) != 0)
    {
        net::close (s);
        return 0;
    }
    std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\n";
    if (! password.empty())
        req += "X-Password: " + password + "\r\n";
    req += "Connection: close\r\n\r\n";
    net::send (s, req.data(), req.size());
    std::string resp;
    char buf[2048];
    for (long n; (n = net::recv (s, buf, sizeof buf)) > 0 && resp.size() < 65536;)
        resp.append (buf, (size_t) n);
    net::close (s);
    if (resp.size() < 12 || resp.rfind ("HTTP/", 0) != 0)
        return 0;
    auto hdrEnd = resp.find ("\r\n\r\n");
    body = hdrEnd == std::string::npos ? std::string() : resp.substr (hdrEnd + 4);
    return std::atoi (resp.substr (9, 3).c_str());
}

std::string jsonString (const std::string& body, const std::string& key)
{
    auto k = body.find ("\"" + key + "\"");
    if (k == std::string::npos)
        return {};
    auto colon = body.find (':', k);
    auto q1 = colon == std::string::npos ? colon : body.find ('"', colon);
    auto q2 = q1 == std::string::npos ? q1 : body.find ('"', q1 + 1);
    if (q2 == std::string::npos)
        return {};
    return body.substr (q1 + 1, q2 - q1 - 1);
}

} // namespace msid
