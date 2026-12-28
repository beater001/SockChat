#include "net/Socket.hpp"

namespace {

template <typename Fn>
bool runSocketOption(std::atomic<SocketHandle> &fdAtomic,
                     std::atomic<int> &lastError, Fn fn) {
  const SocketHandle fd = fdAtomic.load();
  if (fd == INVALID_SOCK) {
    lastError.store(NET_ERR_BADF);
    return false;
  }
  if (!fn(fd)) {
    lastError.store(getLastNetError());
    return false;
  }
  lastError.store(0);
  return true;
}

} // namespace

Socket::Socket(Socket &&other) noexcept
    : fd_(other.fd_.exchange(INVALID_SOCK)),
      lastError_(other.lastError_.exchange(0)) {}

Socket &Socket::operator=(Socket &&other) noexcept {
  if (this == &other)
    return *this;
  closeSocket();
  fd_.store(other.fd_.exchange(INVALID_SOCK));
  lastError_.store(other.lastError_.exchange(0));
  return *this;
}

Socket::~Socket() noexcept { closeSocket(); }

bool Socket::openRawSocket(int type, int protocol, int family) {
  if (family != AF_INET && family != AF_INET6) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }
  SocketHandle handle = ::socket(family, type, protocol);
  if (handle == INVALID_SOCK) {
    lastError_.store(getLastNetError());
    return false;
  }
  closeSocket();
  netConfigureSocketDefaults(handle, type == SOCK_DGRAM);
  fd_.store(handle);
  lastError_.store(0);
  return true;
}

bool Socket::isValid() const noexcept { return fd_.load() != INVALID_SOCK; }

bool Socket::setReuseAddr(bool enable) {
  return runSocketOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetReuseAddr(s, enable);
  });
}

bool Socket::setNonBlocking(bool enable) {
  return runSocketOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetNonBlocking(s, enable);
  });
}

bool Socket::setRecvTimeoutMs(int timeoutMs) {
  if (timeoutMs < 0) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }
  return runSocketOption(fd_, lastError_, [timeoutMs](SocketHandle s) {
    return netSetRecvTimeoutMs(s, timeoutMs);
  });
}

bool Socket::setSendTimeoutMs(int timeoutMs) {
  if (timeoutMs < 0) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }
  return runSocketOption(fd_, lastError_, [timeoutMs](SocketHandle s) {
    return netSetSendTimeoutMs(s, timeoutMs);
  });
}

int Socket::waitReadable(int timeoutMs) const noexcept {
  const SocketHandle fd = fd_.load();
  if (fd == INVALID_SOCK) {
    lastError_.store(NET_ERR_BADF);
    return -1;
  }
  const int res = netWaitReadable(fd, timeoutMs);
  if (res < 0) {
    lastError_.store(getLastNetError());
    return -1;
  }
  lastError_.store(0);
  return res;
}

void Socket::shutdownSocket() noexcept {
  const SocketHandle fd = fd_.load();
  if (fd != INVALID_SOCK) {
    netShutdownSocket(fd);
  }
}

int Socket::lastError() const noexcept { return lastError_.load(); }

SocketHandle Socket::nativeSocket() const noexcept { return fd_.load(); }

void Socket::closeSocket() noexcept {
  const SocketHandle fd = fd_.exchange(INVALID_SOCK);
  if (fd != INVALID_SOCK) {
    netCloseSocket(fd);
  }
}
