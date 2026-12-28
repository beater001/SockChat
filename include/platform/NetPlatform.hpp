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
  #include <cstdint>
  #include <string>
  #include <vector>
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <iphlpapi.h>
  #include <process.h>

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

  struct NetIpv4Broadcast {
    std::string localIp;
    std::string broadcastIp;
  };

  inline std::uint32_t netCurrentProcessId() noexcept {
    return static_cast<std::uint32_t>(::_getpid());
  }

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
  inline bool netIsFatalAcceptError(int err) {
    return err == WSAENOTSOCK || err == WSAEINVAL || err == WSAEMFILE ||
           err == WSAENOBUFS || err == WSAEFAULT;
  }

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

  inline bool netSetTcpExclusiveAddr(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    return setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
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
    return ::send(s, static_cast<const char *>(buf), safeLen, flags);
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
    return ::sendto(s, static_cast<const char *>(buf), safeLen, flags, addr,
                    addrLen);
  }

  inline std::vector<NetIpv4Broadcast> netGetIpv4Broadcasts() {
    std::vector<NetIpv4Broadcast> result;
    ULONG bufSize = 15 * 1024;
    std::vector<unsigned char> buf;
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                        GAA_FLAG_SKIP_DNS_SERVER;
    ULONG ret = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && ret == ERROR_BUFFER_OVERFLOW; ++attempt) {
      buf.resize(bufSize);
      ret = ::GetAdaptersAddresses(
          AF_INET, flags, nullptr,
          reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &bufSize);
    }
    if (ret != NO_ERROR) {
      return result;
    }

    for (auto *adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data());
         adapter != nullptr; adapter = adapter->Next) {
      if (adapter->OperStatus != IfOperStatusUp ||
          adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
        continue;
      }
      for (auto *ua = adapter->FirstUnicastAddress; ua != nullptr;
           ua = ua->Next) {
        if (!ua->Address.lpSockaddr ||
            ua->Address.lpSockaddr->sa_family != AF_INET) {
          continue;
        }
        const ULONG prefixLen = ua->OnLinkPrefixLength;
        if (prefixLen == 0 || prefixLen >= 32) {
          continue;
        }
        const auto *sin =
            reinterpret_cast<const sockaddr_in *>(ua->Address.lpSockaddr);
        const std::uint32_t ipHost = ntohl(sin->sin_addr.s_addr);
        if (ipHost == 0 || (ipHost >> 24) == 127) {
          continue;
        }
        const std::uint32_t maskHost = 0xFFFFFFFFu << (32u - prefixLen);
        const std::uint32_t bcastHost = (ipHost & maskHost) | (~maskHost);
        if (bcastHost == 0 || bcastHost == 0xFFFFFFFFu) {
          continue;
        }

        in_addr localIn{};
        localIn.s_addr = sin->sin_addr.s_addr;
        in_addr bcastIn{};
        bcastIn.s_addr = htonl(bcastHost);
        char localBuf[INET_ADDRSTRLEN]{};
        char bcastBuf[INET_ADDRSTRLEN]{};
        if (::inet_ntop(AF_INET, &localIn, localBuf, sizeof(localBuf)) ==
                nullptr ||
            ::inet_ntop(AF_INET, &bcastIn, bcastBuf, sizeof(bcastBuf)) ==
                nullptr) {
          continue;
        }
        std::string bcastStr(bcastBuf);
        const bool exists = std::any_of(
            result.begin(), result.end(),
            [&bcastStr](const NetIpv4Broadcast &entry) {
              return entry.broadcastIp == bcastStr;
            });
        if (!exists) {
          result.push_back({std::string(localBuf), std::move(bcastStr)});
        }
      }
    }
    return result;
  }
#else
  #include <algorithm>
  #include <arpa/inet.h>
  #include <cerrno>
  #include <chrono>
  #include <csignal>
  #include <cstdint>
  #include <fcntl.h>
  #include <ifaddrs.h>
  #include <mutex>
  #include <net/if.h>
  #include <netdb.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <poll.h>
  #include <string>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <sys/types.h>
  #include <unistd.h>
  #include <vector>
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

  struct NetIpv4Broadcast {
    std::string localIp;
    std::string broadcastIp;
  };

  inline std::uint32_t netCurrentProcessId() noexcept {
    return static_cast<std::uint32_t>(::getpid());
  }

  inline bool netInit() {
    #if !defined(MSG_NOSIGNAL) && !defined(SO_NOSIGPIPE)
      static std::once_flag sigpipeOnce;
      std::call_once(sigpipeOnce, []() {
        struct sigaction sa{};
        sa.sa_handler = SIG_IGN;
        sigemptyset(&sa.sa_mask);
        (void)::sigaction(SIGPIPE, &sa, nullptr);
      });
    #endif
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
  inline bool netIsFatalAcceptError(int err) {
    return err == EBADF || err == EINVAL || err == EMFILE || err == ENFILE ||
           err == ENOTSOCK || err == ENOBUFS || err == ENOMEM || err == EFAULT;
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

  inline bool netSetTcpExclusiveAddr(SocketHandle s, bool enable = true) {
    return netSetReuseAddr(s, enable);
  }

  inline bool netSetUdpReuseAddr(SocketHandle s, bool enable = true) {
    int yes = enable ? 1 : 0;
    if (setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) != 0) {
      return false;
    }
    #ifdef SO_REUSEPORT
      if (setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes)) != 0) {
        const int savedErr = errno;
        if (savedErr == ENOPROTOOPT) {
          return true;
        }
        int undo = enable ? 0 : 1;
        (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &undo, sizeof(undo));
        errno = savedErr;
        return false;
      }
    #endif
    return true;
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
    bool firstAttempt = true;
    for (;;) {
      int remainingMs = -1;
      if (timeoutMs >= 0) {
        if (timeoutMs == 0) {
          if (!firstAttempt)
            return 0;
          remainingMs = 0;
        } else {
          const auto now = std::chrono::steady_clock::now();
          if (now >= deadline)
            return 0;
          remainingMs = static_cast<int>(
              std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                    now)
                  .count());
          if (remainingMs == 0)
            remainingMs = 1;
        }
      }
      firstAttempt = false;
      pollfd pfd{};
      pfd.fd = s;
      pfd.events = events;
      const int rc = ::poll(&pfd, 1, remainingMs);
      if (rc > 0) {
        if ((pfd.revents & POLLNVAL) != 0) {
          errno = EBADF;
          return -1;
        }
        return 1;
      }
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

  inline std::vector<NetIpv4Broadcast> netGetIpv4Broadcasts() {
    std::vector<NetIpv4Broadcast> result;
    ifaddrs *ifList = nullptr;
    if (::getifaddrs(&ifList) != 0 || ifList == nullptr) {
      return result;
    }
    for (ifaddrs *ifa = ifList; ifa != nullptr; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) {
        continue;
      }
      if ((ifa->ifa_flags & IFF_UP) == 0 ||
          (ifa->ifa_flags & IFF_LOOPBACK) != 0 ||
          (ifa->ifa_flags & IFF_BROADCAST) == 0) {
        continue;
      }
      const auto *localSin =
          reinterpret_cast<const sockaddr_in *>(ifa->ifa_addr);
      const std::uint32_t ipHost = ntohl(localSin->sin_addr.s_addr);
      if (ipHost == 0 || (ipHost >> 24) == 127) {
        continue;
      }

      std::uint32_t bcastNet = 0;
      if (ifa->ifa_broadaddr && ifa->ifa_broadaddr->sa_family == AF_INET) {
        bcastNet =
            reinterpret_cast<const sockaddr_in *>(ifa->ifa_broadaddr)
                ->sin_addr.s_addr;
      }
      if ((bcastNet == 0 || bcastNet == INADDR_BROADCAST) &&
          ifa->ifa_netmask && ifa->ifa_netmask->sa_family == AF_INET) {
        const std::uint32_t maskNet =
            reinterpret_cast<const sockaddr_in *>(ifa->ifa_netmask)
                ->sin_addr.s_addr;
        if (maskNet != 0 && maskNet != 0xFFFFFFFFu) {
          bcastNet = (localSin->sin_addr.s_addr & maskNet) | (~maskNet);
        }
      }
      if (bcastNet == 0 || bcastNet == INADDR_BROADCAST) {
        continue;
      }

      in_addr bcastIn{};
      bcastIn.s_addr = bcastNet;
      char localBuf[INET_ADDRSTRLEN]{};
      char bcastBuf[INET_ADDRSTRLEN]{};
      if (::inet_ntop(AF_INET, &localSin->sin_addr, localBuf,
                      sizeof(localBuf)) == nullptr ||
          ::inet_ntop(AF_INET, &bcastIn, bcastBuf, sizeof(bcastBuf)) ==
              nullptr) {
        continue;
      }
      std::string bcastStr(bcastBuf);
      const bool exists = std::any_of(
          result.begin(), result.end(),
          [&bcastStr](const NetIpv4Broadcast &entry) {
            return entry.broadcastIp == bcastStr;
          });
      if (!exists) {
        result.push_back({std::string(localBuf), std::move(bcastStr)});
      }
    }
    ::freeifaddrs(ifList);
    return result;
  }
#endif
