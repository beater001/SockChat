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
  constexpr int NET_ERR_TIMEDOUT = WSAETIMEDOUT;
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
  inline void netShutdownSocket(SocketHandle s) {
    if (s != INVALID_SOCK)
      ::shutdown(s, SD_BOTH);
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
  inline bool netSetSendTimeoutMs(SocketHandle s, int timeoutMs) {
    if (timeoutMs < 0)
      return false;
    DWORD tv = static_cast<DWORD>(timeoutMs);
    return setsockopt(s, SOL_SOCKET, SO_SNDTIMEO,
                      reinterpret_cast<const char *>(&tv), sizeof(tv)) == 0;
  }
  inline bool netSetNoDelay(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, IPPROTO_TCP, TCP_NODELAY,
                      reinterpret_cast<const char *>(&yes), sizeof(yes)) == 0;
  }
  inline bool netGetSocketError(SocketHandle s, int &outErr) {
    int err = 0;
    int len = sizeof(err);
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err),
                   &len) != 0) {
      return false;
    }
    outErr = err;
    return true;
  }
  inline int netWaitReadable(SocketHandle s, int timeoutMs) {
    if (s == INVALID_SOCK)
      return -1;
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(s, &readSet);
    timeval tv{};
    timeval *tvPtr = nullptr;
    if (timeoutMs >= 0) {
      tv.tv_sec = timeoutMs / 1000;
      tv.tv_usec = (timeoutMs % 1000) * 1000;
      tvPtr = &tv;
    }
    int rc = ::select(0, &readSet, nullptr, nullptr, tvPtr);
    if (rc > 0)
      return 1;
    return (rc == 0) ? 0 : -1;
  }
  inline int netWaitConnect(SocketHandle s, int timeoutMs) {
    if (s == INVALID_SOCK)
      return -1;
    fd_set writeSet;
    fd_set exceptSet;
    FD_ZERO(&writeSet);
    FD_ZERO(&exceptSet);
    FD_SET(s, &writeSet);
    FD_SET(s, &exceptSet);
    timeval tv{};
    timeval *tvPtr = nullptr;
    if (timeoutMs >= 0) {
      tv.tv_sec = timeoutMs / 1000;
      tv.tv_usec = (timeoutMs % 1000) * 1000;
      tvPtr = &tv;
    }
    int rc = ::select(0, nullptr, &writeSet, &exceptSet, tvPtr);
    if (rc > 0)
      return 1;
    return (rc == 0) ? 0 : -1;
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
  #include <chrono>
  #include <csignal>
  #include <fcntl.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <poll.h>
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
  constexpr int NET_ERR_TIMEDOUT = ETIMEDOUT;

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
  inline void netShutdownSocket(SocketHandle s) {
    if (s != INVALID_SOCK)
      ::shutdown(s, SHUT_RDWR);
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
  inline bool netSetSendTimeoutMs(SocketHandle s, int timeoutMs) {
    if (timeoutMs < 0)
      return false;
    struct timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    return setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
  }
  inline bool netSetNoDelay(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes)) == 0;
  }
  inline bool netGetSocketError(SocketHandle s, int &outErr) {
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) != 0)
      return false;
    outErr = err;
    return true;
  }
  inline int netWaitEvent(SocketHandle s, short events, int timeoutMs) {
    if (s == INVALID_SOCK)
      return -1;
    const auto deadline =
        (timeoutMs >= 0)
            ? std::chrono::steady_clock::now() +
                  std::chrono::milliseconds(timeoutMs)
            : std::chrono::steady_clock::time_point{};
    for (;;) {
      int remainingMs = -1;
      if (timeoutMs >= 0) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
          return 0;
        remainingMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
                .count());
        if (remainingMs == 0 && timeoutMs > 0)
          remainingMs = 1;
      }
      pollfd pfd{};
      pfd.fd = s;
      pfd.events = events;
      const int rc = ::poll(&pfd, 1, remainingMs);
      if (rc > 0)
        return 1;
      if (rc == 0)
        return 0;
      if (errno == EINTR)
        continue;
      return -1;
    }
  }
  inline int netWaitReadable(SocketHandle s, int timeoutMs) {
    return netWaitEvent(s, POLLIN, timeoutMs);
  }
  inline int netWaitConnect(SocketHandle s, int timeoutMs) {
    return netWaitEvent(s, POLLOUT, timeoutMs);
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
