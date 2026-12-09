#include "net/UdpSocket.hpp"
#include "net/SockAddr.hpp"
#include "platform/NetPlatform.hpp"
#include <cstdint>

namespace {

template <typename Fn>
bool runUdpOption(SocketHandle fd, int &lastError, Fn fn) {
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

bool UdpSocket::openSocket(int family) {
  return openRawSocket(SOCK_DGRAM, IPPROTO_UDP, family);
}

bool UdpSocket::setReuseAddr(bool enable) {
  return runUdpOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetUdpReuseAddr(s, enable);
  });
}

bool UdpSocket::setBroadcast(bool enable) {
  return runUdpOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetBroadcast(s, enable);
  });
}

bool UdpSocket::createListener(std::uint16_t port) {
  if (!openSocket(AF_INET))
    return false;

  auto closeWithError = [this](int err) {
    closeSocket();
    lastError_ = err;
    return false;
  };

  if (!setReuseAddr(true))
    return closeWithError(lastError_);

  SockAddr bindAddr = SockAddr::any(port, AF_INET);
  if (::bind(fd_, bindAddr.getPointerAddr(), bindAddr.getAddrSize()) ==
      SOCK_ERROR) {
    return closeWithError(getLastNetError());
  }

  lastError_ = 0;
  return true;
}

NetResult UdpSocket::recvFrom(SockAddr &addr, void *buf,
                              std::size_t bytes) const {
  addr = SockAddr();
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return SOCK_ERROR;
  }
  if (bytes > 0 && buf == nullptr) {
    lastError_ = NET_ERR_INVAL;
    return SOCK_ERROR;
  }

  for (;;) {
    SockAddr sender;
    SockLen len = sender.getStorageSize();
    NetResult n = netRecvFrom(fd_, buf, bytes, sender.getPointerAddr(), &len);
    if (n != SOCK_ERROR) {
      addr = sender;
      lastError_ = 0;
      return n;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return SOCK_ERROR;
  }
}

NetResult UdpSocket::sendTo(const SockAddr &addr, const void *buf,
                            std::size_t bytes) const {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return SOCK_ERROR;
  }
  if (!addr.isValid() || (bytes > 0 && buf == nullptr)) {
    lastError_ = NET_ERR_INVAL;
    return SOCK_ERROR;
  }

  for (;;) {
    NetResult n =
        netSendTo(fd_, buf, bytes, addr.getPointerAddr(), addr.getAddrSize());
    if (n != SOCK_ERROR) {
      lastError_ = 0;
      return n;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return SOCK_ERROR;
  }
}
bool UdpSocket::bindAddr(const SockAddr &addr) {
  if (!isValid() ) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (!addr.isValid()){
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  if (::bind(fd_, addr.getPointerAddr(), addr.getAddrSize()) == SOCK_ERROR) {
    lastError_ = getLastNetError();
    return false;
  }
  lastError_ = 0;
  return true;
}
