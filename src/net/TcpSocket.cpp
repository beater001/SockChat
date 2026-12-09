#include "net/TcpSocket.hpp"
#include <cstdint>

bool TcpSocket::openSocket(int family) {
  return openRawSocket(SOCK_STREAM, IPPROTO_TCP, family);
}

bool TcpSocket::connectTo(const SockAddr &addr) {
  if (!addr.isValid()) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  const bool openedHere = !isValid();
  if (openedHere && !openSocket(addr.getFamily()))
    return false;

  if (::connect(fd_, addr.getPointerAddr(), addr.getAddrSize()) == SOCK_ERROR) {
    int err = getLastNetError();
    if (openedHere)
      closeSocket();
    lastError_ = err;
    return false;
  }
  lastError_ = 0;
  return true;
}

bool TcpSocket::connectTo(const SockAddr &addr, int timeoutMs) {
  if (!addr.isValid() || timeoutMs < 0) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  const bool openedHere = !isValid();
  if (openedHere && !openSocket(addr.getFamily()))
    return false;

  auto failConnect = [this, openedHere](int err) {
    if (openedHere)
      closeSocket();
    else
      setNonBlocking(false);
    lastError_ = err;
    return false;
  };

  if (!setNonBlocking(true))
    return failConnect(lastError_);

  if (::connect(fd_, addr.getPointerAddr(), addr.getAddrSize()) == 0) {
    if (!setNonBlocking(false))
      return failConnect(lastError_);
    lastError_ = 0;
    return true;
  }

  int err = getLastNetError();
  if (!netIsInProgress(err))
    return failConnect(err);

  const int waitRes = netWaitConnect(fd_, timeoutMs);
  if (waitRes == 0)
    return failConnect(NET_ERR_TIMEDOUT);
  if (waitRes < 0)
    return failConnect(getLastNetError());

  int soErr = 0;
  if (!netGetSocketError(fd_, soErr))
    return failConnect(getLastNetError());
  if (soErr != 0)
    return failConnect(soErr);

  if (!setNonBlocking(false))
    return failConnect(lastError_);

  lastError_ = 0;
  return true;
}

bool TcpSocket::setNoDelay(bool enable) {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (!netSetNoDelay(fd_, enable)) {
    lastError_ = getLastNetError();
    return false;
  }
  lastError_ = 0;
  return true;
}

bool TcpSocket::createListener(std::uint16_t port, int backlog) {
  if (backlog < 0) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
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
  if (::listen(fd_, backlog) == SOCK_ERROR)
    return closeWithError(getLastNetError());

  lastError_ = 0;
  return true;
}

TcpSocket TcpSocket::acceptClient(SockAddr &addr) {
  addr = SockAddr();
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return TcpSocket{};
  }

  for (;;) {
    SockAddr peer;
    SockLen len = peer.getStorageSize();
    SocketHandle clientFd = ::accept(fd_, peer.getPointerAddr(), &len);
    if (clientFd != INVALID_SOCK) {
      TcpSocket client;
      client.fd_ = clientFd;
      client.lastError_ = 0;
      addr = peer;
      lastError_ = 0;
      return client;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return TcpSocket{};
  }
}

bool TcpSocket::sendAll(const void *buf, std::size_t bytes) const {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (bytes == 0) {
    lastError_ = 0;
    return true;
  }
  if (buf == nullptr) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }

  const auto *ptr = static_cast<const std::uint8_t *>(buf);
  std::size_t sent = 0;
  while (sent < bytes) {
    NetResult n = netSend(fd_, ptr + sent, bytes - sent);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      lastError_ = 0;
      return false;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return false;
  }

  lastError_ = 0;
  return true;
}

bool TcpSocket::recvAll(void *buf, std::size_t bytes) const {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (bytes == 0) {
    lastError_ = 0;
    return true;
  }
  if (buf == nullptr) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }

  auto *ptr = static_cast<std::uint8_t *>(buf);
  std::size_t received = 0;
  while (received < bytes) {
    NetResult n = netRecv(fd_, ptr + received, bytes - received);
    if (n > 0) {
      received += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      // Clean peer close (EOF): keep lastError_ = 0 so callers distinguish EOF.
      lastError_ = 0;
      return false;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return false;
  }

  lastError_ = 0;
  return true;
}
