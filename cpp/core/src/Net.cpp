#include "msid/Net.h"

#include <cstring>
#include <mutex>

#ifdef _WIN32
 #include <mstcpip.h>
 #ifndef SIO_UDP_CONNRESET
  #define SIO_UDP_CONNRESET _WSAIOW (IOC_VENDOR, 12)
 #endif
 #ifndef SIO_TCP_INITIAL_RTO
  #define SIO_TCP_INITIAL_RTO _WSAIOW (IOC_VENDOR, 17)
 #endif
#endif

namespace msid::net {

#ifdef _WIN32

void startup()
{
    static std::once_flag once;
    std::call_once (once, [] {
        WSADATA d;
        WSAStartup (MAKEWORD (2, 2), &d);   // left running: sockets live until the process ends
    });
}

Socket open (int type)
{
    startup();
    auto s = ::socket (AF_INET, type, 0);
    if (s == INVALID_SOCKET)
        return kNone;
    DWORD bytes = 0;
    if (type == SOCK_DGRAM)
    {
        // otherwise one ICMP "port unreachable" makes the next recv fail with WSAECONNRESET
        BOOL off = FALSE;
        WSAIoctl (s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &bytes, nullptr, nullptr);
    }
    else
    {
        // Windows answers a refused connect (RST) by trying twice more: 2 s before connect()
        // fails, where macOS fails at once (e.g. the C64U's DMA service off, before falling back
        // to HTTP). One SYN retransmission: refused in 0.5 s, and a lost SYN is still sent again.
        struct { USHORT rtt; UCHAR maxSynRetransmissions; } rto { 0xFFFF /* default RTT */, 1 };
        WSAIoctl (s, SIO_TCP_INITIAL_RTO, &rto, sizeof rto, nullptr, 0, &bytes, nullptr, nullptr);
    }
    return (Socket) s;
}

void close (Socket s)
{
    if (s != kNone)
        ::closesocket (sys (s));
}

int lastError() { return WSAGetLastError(); }

std::string errorText (int err)
{
    char buf[256] {};
    auto n = FormatMessageA (FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, (DWORD) err,
                             MAKELANGID (LANG_NEUTRAL, SUBLANG_DEFAULT), buf, sizeof buf, nullptr);
    std::string s (buf, n);
    while (! s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '.'))
        s.pop_back();   // "No connection could be made...\r\n" -> one line, as strerror gives
    return s.empty() ? "socket error " + std::to_string (err) : s;
}

bool connectPending (int err) { return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS; }

void setNonBlocking (Socket s, bool on)
{
    u_long mode = on ? 1 : 0;
    ioctlsocket (sys (s), FIONBIO, &mode);
}

void setTimeouts (Socket s, double seconds)
{
    DWORD ms = (DWORD) (seconds * 1000.0);
    setsockopt (sys (s), SOL_SOCKET, SO_RCVTIMEO, (const char*) &ms, sizeof ms);
    setsockopt (sys (s), SOL_SOCKET, SO_SNDTIMEO, (const char*) &ms, sizeof ms);
}

long send (Socket s, const void* data, std::size_t length)
{
    return ::send (sys (s), (const char*) data, (int) length, 0);
}

long recv (Socket s, void* data, std::size_t length)
{
    return ::recv (sys (s), (char*) data, (int) length, 0);
}

int poll (PollFd* fds, std::size_t count, int timeoutMs)
{
    return WSAPoll (fds, (ULONG) count, timeoutMs);
}

#else

void startup() {}

Socket open (int type)
{
    int s = ::socket (AF_INET, type, 0);
    if (s < 0)
        return kNone;
   #ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt (s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);   // a closed peer is an error, not a signal
   #endif
    return s;
}

void close (Socket s)
{
    if (s != kNone)
        ::close (sys (s));
}

int lastError() { return errno; }

std::string errorText (int err) { return std::strerror (err); }

bool connectPending (int err) { return err == EINPROGRESS; }

void setNonBlocking (Socket s, bool on)
{
    int fl = fcntl (sys (s), F_GETFL, 0);
    fcntl (sys (s), F_SETFL, on ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK));
}

void setTimeouts (Socket s, double seconds)
{
    timeval tv;
    tv.tv_sec = (time_t) seconds;
    tv.tv_usec = (suseconds_t) ((seconds - (double) tv.tv_sec) * 1e6);
    setsockopt (sys (s), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt (sys (s), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

long send (Socket s, const void* data, std::size_t length)
{
    return (long) ::send (sys (s), data, length, 0);
}

long recv (Socket s, void* data, std::size_t length)
{
    return (long) ::recv (sys (s), data, length, 0);
}

int poll (PollFd* fds, std::size_t count, int timeoutMs)
{
    return ::poll (fds, (nfds_t) count, timeoutMs);
}

#endif

int pendingError (Socket s)
{
    int err = 0;
    socklen_t len = sizeof err;
    if (getsockopt (sys (s), SOL_SOCKET, SO_ERROR, (char*) &err, &len) != 0)
        return lastError();
    return err;
}

void setNoDelay (Socket s)
{
    int one = 1;
    setsockopt (sys (s), IPPROTO_TCP, TCP_NODELAY, (const char*) &one, sizeof one);
}

void setReceiveBuffer (Socket s, int bytes)
{
    setsockopt (sys (s), SOL_SOCKET, SO_RCVBUF, (const char*) &bytes, sizeof bytes);
}

void setReuseAddress (Socket s)
{
   #ifdef _WIN32
    // Winsock's SO_REUSEADDR lets another socket take over a port that is in use; a port in
    // TIME_WAIT can be bound again without it anyway
    (void) s;
   #else
    int one = 1;
    setsockopt (sys (s), SOL_SOCKET, SO_REUSEADDR, (const char*) &one, sizeof one);
   #endif
}

int connect (Socket s, const sockaddr* address, std::size_t length)
{
    return ::connect (sys (s), address, (socklen_t) length);
}

long sendTo (Socket s, const void* data, std::size_t length, const sockaddr_in& to)
{
   #ifdef _WIN32
    return (long) ::sendto (sys (s), (const char*) data, (int) length, 0, (const sockaddr*) &to, (int) sizeof to);
   #else
    return (long) ::sendto (sys (s), data, length, 0, (const sockaddr*) &to, sizeof to);
   #endif
}

Socket listenLoopback (int backlog, int& port)
{
    auto s = open (SOCK_STREAM);
    if (s == kNone)
        return kNone;
    setReuseAddress (s);
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
    socklen_t len = sizeof a;
    if (::bind (sys (s), (sockaddr*) &a, sizeof a) != 0 || getsockname (sys (s), (sockaddr*) &a, &len) != 0
        || ::listen (sys (s), backlog) != 0)
    {
        close (s);
        return kNone;
    }
    port = ntohs (a.sin_port);
    return s;
}

Socket accept (Socket listening)
{
    auto c = ::accept (sys (listening), nullptr, nullptr);
   #ifdef _WIN32
    return c == INVALID_SOCKET ? kNone : (Socket) c;
   #else
    return c < 0 ? kNone : (Socket) c;
   #endif
}

void shutdown (Socket s)
{
   #ifdef _WIN32
    ::shutdown (sys (s), SD_BOTH);
   #else
    ::shutdown (sys (s), SHUT_RDWR);
   #endif
}

bool resolve (const std::string& host, int port, sockaddr_in& out)
{
    out = {};
    out.sin_family = AF_INET;
    out.sin_port = htons ((uint16_t) port);
    if (inet_pton (AF_INET, host.c_str(), &out.sin_addr) == 1)
        return true;
    startup();   // Winsock must be up before getaddrinfo
    addrinfo hints {}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo (host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr)
        return false;
    out.sin_addr = ((sockaddr_in*) res->ai_addr)->sin_addr;
    freeaddrinfo (res);
    return true;
}

} // namespace msid::net
