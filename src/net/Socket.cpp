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

int Socket::lastError() const noexcept { return lastError_; }

SocketHandle Socket::nativeSocket() const noexcept { return fd_; }

void Socket::closeSocket() noexcept {
  if (fd_ != INVALID_SOCK) {
    netCloseSocket(fd_);
    fd_ = INVALID_SOCK;
  }
}
