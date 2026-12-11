// Sockets on macOS (BSD sockets) and Windows (Winsock) behind one small API, so the transports,
// the finder and the audio stream are written once.
//
// Include it in .cpp files only: on Windows it brings in winsock2.h, which must come before any
// windows.h. Headers store a socket as net::Socket's underlying type, std::intptr_t.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <winsock2.h>
 #include <ws2tcpip.h>
#else
 #include <arpa/inet.h>
 #include <cerrno>
 #include <fcntl.h>
 #include <netdb.h>
 #include <netinet/in.h>
 #include <netinet/tcp.h>
 #include <poll.h>
 #include <sys/socket.h>
 #include <unistd.h>
#endif

namespace msid::net {

using Socket = std::intptr_t;   // an int fd, or a Winsock SOCKET
constexpr Socket kNone = -1;

#ifdef _WIN32
using PollFd = WSAPOLLFD;
inline SOCKET sys (Socket s) { return (SOCKET) s; }
#else
using PollFd = pollfd;
inline int sys (Socket s) { return (int) s; }
#endif

/// Starts Winsock (once; any thread). Nothing to do elsewhere. open() and resolve() call it.
void startup();

/// A new IPv4 socket (SOCK_STREAM or SOCK_DGRAM), with SIGPIPE off where that is a socket
/// option. kNone on failure.
Socket open (int type);
void close (Socket);

/// The last socket error (errno / WSAGetLastError) and its text.
int lastError();
std::string errorText (int err);
inline std::string lastErrorText() { return errorText (lastError()); }
/// A non-blocking connect() that is under way (EINPROGRESS / WSAEWOULDBLOCK).
bool connectPending (int err);
/// SO_ERROR: the result of a non-blocking connect (0 = connected).
int pendingError (Socket);

void setNonBlocking (Socket, bool);
/// Receive and send timeouts.
void setTimeouts (Socket, double seconds);
void setNoDelay (Socket);
void setReceiveBuffer (Socket, int bytes);
void setReuseAddress (Socket);

int connect (Socket, const sockaddr* address, std::size_t length);
/// Bytes sent / received, 0 = closed (recv), < 0 = error.
long send (Socket, const void* data, std::size_t length);
long recv (Socket, void* data, std::size_t length);
/// A datagram to address.
long sendTo (Socket, const void* data, std::size_t length, const sockaddr_in& to);
int poll (PollFd* fds, std::size_t count, int timeoutMs);

/// Servers (the tests' fake C64U): a TCP socket listening on 127.0.0.1 at a free port, which
/// is put in port. kNone on failure.
Socket listenLoopback (int backlog, int& port);
/// The next connection, or kNone once the listening socket is shut down.
Socket accept (Socket listening);
/// Shuts both directions, which also wakes a thread blocked in accept / recv on it.
void shutdown (Socket);

/// An IPv4 address for host (a dotted quad or a name) and port. False if it can't be resolved.
bool resolve (const std::string& host, int port, sockaddr_in& out);

} // namespace msid::net
