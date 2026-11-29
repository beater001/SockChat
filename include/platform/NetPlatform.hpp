#pragma once
#include <cstddef>
using NetResult = std::ptrdiff_t;
#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <algorithm>
  #include <climits>
  #include <winsock2.h>
  #include <ws2tcpip.h>

  using SocketHandle = SOCKET;
  using SockLen = int;
  constexpr SocketHandle INVALID_SOCK = INVALID_SOCKET;
  constexpr int SOCK_ERROR = SOCKET_ERROR;
  constexpr int NET_SEND_FLAGS = 0;
  constexpr int NET_ERR_BADF = WSAENOTSOCK;
  constexpr int NET_ERR_INVAL = WSAEINVAL;
  #ifndef SIO_UDP_CONNRESET
    #define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
  #endif

  inline bool netInit() {
    WSADATA wsa{};
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
  }
  inline void netCleanup() { WSACleanup(); }
  inline void netCloseSocket(SocketHandle s) {
    if (s != INVALID_SOCK)
      closesocket(s);
  }
  inline int getLastNetError() { return WSAGetLastError(); }
  inline bool netIsInterrupted(int err) { return err == WSAEINTR; }
  inline bool netIsWouldBlock(int err) { return err == WSAEWOULDBLOCK; }
  inline bool netIsInProgress(int err) { return err == WSAEWOULDBLOCK; }
  inline bool netIsTimedOut(int err) { return err == WSAETIMEDOUT; }

  inline void netConfigureSocketDefaults(SocketHandle s, bool isUdp) {
    if (isUdp) {
      DWORD bytesReturned = 0;
      BOOL newBehavior = FALSE;
      ::WSAIoctl(s, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior),
                 nullptr, 0, &bytesReturned, nullptr, nullptr);
    }
  }

  inline bool netSetReuseAddr(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
                      reinterpret_cast<const char *>(&yes), sizeof(yes)) == 0;
  }

  inline bool netSetUdpReuseAddr(SocketHandle s, bool enable = true) {
    return netSetReuseAddr(s, enable);
  }

  inline bool netSetBroadcast(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, SOL_SOCKET, SO_BROADCAST,
                      reinterpret_cast<const char *>(&yes), sizeof(yes)) == 0;
  }

  inline bool netSetNonBlocking(SocketHandle s, bool nonBlocking = true) {
    u_long mode = nonBlocking ? 1 : 0;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
  }
  inline bool netSetRecvTimeoutMs(SocketHandle s, int timeoutMs) {
    if (timeoutMs < 0)
      return false;
    DWORD tv = static_cast<DWORD>(timeoutMs);
    return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO,
                      reinterpret_cast<const char *>(&tv), sizeof(tv)) == 0;
  }
  inline NetResult netRecv(SocketHandle s, void *buf, std::size_t len,
                           int flags = 0) {
    int safeLen = static_cast<int>(std::min<std::size_t>(len, INT_MAX));
    return ::recv(s, static_cast<char *>(buf), safeLen, flags);
  }

  inline NetResult netSend(SocketHandle s, const void *buf, std::size_t len,
                           int flags = 0) {
    int safeLen = static_cast<int>(std::min<std::size_t>(len, INT_MAX));
    return ::send(s, static_cast<const char *>(buf), safeLen,
                  flags | NET_SEND_FLAGS);
  }

  inline NetResult netRecvFrom(SocketHandle s, void *buf, std::size_t len,
                               sockaddr *addr, SockLen *addrLen, int flags = 0) {
    int safeLen = static_cast<int>(std::min<std::size_t>(len, INT_MAX));
    return ::recvfrom(s, static_cast<char *>(buf), safeLen, flags, addr, addrLen);
  }

  inline NetResult netSendTo(SocketHandle s, const void *buf, std::size_t len,
                             const sockaddr *addr, SockLen addrLen,
                             int flags = 0) {
    int safeLen = static_cast<int>(std::min<std::size_t>(len, INT_MAX));
    return ::sendto(s, static_cast<const char *>(buf), safeLen,
                    flags | NET_SEND_FLAGS, addr, addrLen);
  }
#else
  #include <arpa/inet.h>
  #include <cerrno>
  #include <csignal>
  #include <fcntl.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <sys/types.h>
  #include <unistd.h>
  using SocketHandle = int;
  using SockLen = socklen_t;
  constexpr SocketHandle INVALID_SOCK = -1;
  constexpr int SOCK_ERROR = -1;
  constexpr int NET_ERR_BADF = EBADF;
  constexpr int NET_ERR_INVAL = EINVAL;

  #ifdef MSG_NOSIGNAL
    constexpr int NET_SEND_FLAGS = MSG_NOSIGNAL;
  #else
    constexpr int NET_SEND_FLAGS = 0;
  #endif

  inline bool netInit() {
    std::signal(SIGPIPE, SIG_IGN);
    return true;
  }
  inline void netCleanup() {}
  inline void netCloseSocket(SocketHandle s) {
    if (s != INVALID_SOCK)
      close(s);
  }
  inline int getLastNetError() { return errno; }
  inline bool netIsInterrupted(int err) { return err == EINTR; }
  inline bool netIsWouldBlock(int err) {
    return err == EAGAIN || err == EWOULDBLOCK;
  }
  inline bool netIsInProgress(int err) { return err == EINPROGRESS; }
  inline bool netIsTimedOut(int err) {
    return err == ETIMEDOUT || err == EAGAIN || err == EWOULDBLOCK;
  }

  inline void netConfigureSocketDefaults(SocketHandle s, bool) {
    #ifdef SO_NOSIGPIPE
      int yes = 1;
      ::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof(yes));
    #else
      (void)s;
    #endif
  }

  inline bool netSetReuseAddr(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == 0;
  }

  inline bool netSetUdpReuseAddr(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    bool res = setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == 0;
    #ifdef SO_REUSEPORT
      res = res && setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes)) == 0;
    #endif
    return res;
  }

  inline bool netSetBroadcast(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes)) == 0;
  }

  inline bool netSetNonBlocking(SocketHandle s, bool nonBlocking = true) {
    int flags = fcntl(s, F_GETFL, 0);
    if (flags == -1)
      return false;
    flags = nonBlocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return fcntl(s, F_SETFL, flags) != -1;
  }
  inline bool netSetRecvTimeoutMs(SocketHandle s, int timeoutMs) {
    if (timeoutMs < 0)
      return false;
    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
  }
  inline NetResult netRecv(SocketHandle s, void *buf, std::size_t len,
                           int flags = 0) {
    return ::recv(s, buf, len, flags);
  }

  inline NetResult netSend(SocketHandle s, const void *buf, std::size_t len,
                           int flags = 0) {
    return ::send(s, buf, len, flags | NET_SEND_FLAGS);
  }

  inline NetResult netRecvFrom(SocketHandle s, void *buf, std::size_t len,
                               sockaddr *addr, SockLen *addrLen, int flags = 0) {
    return ::recvfrom(s, buf, len, flags, addr, addrLen);
  }

  inline NetResult netSendTo(SocketHandle s, const void *buf, std::size_t len,
                             const sockaddr *addr, SockLen addrLen,
                             int flags = 0) {
    return ::sendto(s, buf, len, flags | NET_SEND_FLAGS, addr, addrLen);
  }
#endif
