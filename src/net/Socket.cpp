#include "net/Socket.hpp"

namespace {

template <typename Fn>
bool runSocketOption(SocketHandle fd, int &lastError, Fn fn) {
  if (fd == INVALID_SOCK) {
    lastError = NET_ERR_BADF;
    return false;
  }
  if (!fn(fd)) {
    lastError = getLastNetError();
    return false;
  }
  lastError = 0;
  return true;
}

} // namespace

Socket::Socket(Socket &&other) noexcept
    : fd_(other.fd_), lastError_(other.lastError_) {
  other.fd_ = INVALID_SOCK;
  other.lastError_ = 0;
}

Socket &Socket::operator=(Socket &&other) noexcept {
  if (this == &other)
    return *this;
  closeSocket();
  fd_ = other.fd_;
  lastError_ = other.lastError_;
  other.fd_ = INVALID_SOCK;
  other.lastError_ = 0;
  return *this;
}

Socket::~Socket() noexcept { closeSocket(); }

bool Socket::openRawSocket(int type, int protocol, int family) {
  if (family != AF_INET && family != AF_INET6) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  closeSocket();
  SocketHandle handle = ::socket(family, type, protocol);
  if (handle == INVALID_SOCK) {
    lastError_ = getLastNetError();
    return false;
  }
  netConfigureSocketDefaults(handle, type == SOCK_DGRAM);
  fd_ = handle;
  lastError_ = 0;
  return true;
}

bool Socket::isValid() const noexcept { return fd_ != INVALID_SOCK; }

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
  return runSocketOption(fd_, lastError_, [timeoutMs](SocketHandle s) {
    return netSetRecvTimeoutMs(s, timeoutMs);
  });
}

bool Socket::setSendTimeoutMs(int timeoutMs) {
  return runSocketOption(fd_, lastError_, [timeoutMs](SocketHandle s) {
    return netSetSendTimeoutMs(s, timeoutMs);
  });
}

int Socket::waitReadable(int timeoutMs) const noexcept {
  if (fd_ == INVALID_SOCK) {
    lastError_ = NET_ERR_BADF;
    return -1;
  }
  const int res = netWaitReadable(fd_, timeoutMs);
  if (res < 0) {
    lastError_ = getLastNetError();
    return -1;
  }
  lastError_ = 0;
  return res;
}

void Socket::shutdownSocket() noexcept {
  if (fd_ != INVALID_SOCK) {
    netShutdownSocket(fd_);
  }
}

int Socket::lastError() const noexcept { return lastError_; }

SocketHandle Socket::nativeSocket() const noexcept { return fd_; }

void Socket::closeSocket() noexcept {
  if (fd_ != INVALID_SOCK) {
    netCloseSocket(fd_);
    fd_ = INVALID_SOCK;
  }
}
