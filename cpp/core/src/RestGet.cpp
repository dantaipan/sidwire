#include "msid/RestGet.h"

#include <cstdlib>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

namespace msid {

int httpGet (const std::string& host, int port, const std::string& password, const std::string& path,
             std::string& body)
{
    addrinfo hints {}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo (host.c_str(), std::to_string (port).c_str(), &hints, &res) != 0 || res == nullptr)
        return 0;
    int s = ::socket (AF_INET, SOCK_STREAM, 0);
    if (s < 0)
    {
        freeaddrinfo (res);
        return 0;
    }
    timeval tv { 2, 0 };
    setsockopt (s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt (s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt (s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    int rc = ::connect (s, res->ai_addr, res->ai_addrlen);
    freeaddrinfo (res);
    if (rc != 0)
    {
        ::close (s);
        return 0;
    }
    std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\n";
    if (! password.empty())
        req += "X-Password: " + password + "\r\n";
    req += "Connection: close\r\n\r\n";
    ::send (s, req.data(), req.size(), 0);
    std::string resp;
    char buf[2048];
    for (ssize_t n; (n = ::recv (s, buf, sizeof buf, 0)) > 0 && resp.size() < 65536;)
        resp.append (buf, (size_t) n);
    ::close (s);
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
