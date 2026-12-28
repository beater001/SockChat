#include "net/TcpSocket.hpp"
#include <cstdint>

bool TcpSocket::openSocket(int family) {
  return openRawSocket(SOCK_STREAM, IPPROTO_TCP, family);
}

bool TcpSocket::connectTo(const SockAddr &addr) {
  if (!addr.isValid()) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }
  const bool openedHere = !isValid();
  if (openedHere && !openSocket(addr.getFamily()))
    return false;

  const SocketHandle fd = fd_.load();
  if (::connect(fd, addr.getPointerAddr(), addr.getAddrSize()) == SOCK_ERROR) {
    int err = getLastNetError();
    if (netIsInterrupted(err)) {
      const int waitRes = netWaitConnect(fd, -1);
      if (waitRes > 0) {
        int soErr = 0;
        if (netGetSocketError(fd, soErr) && soErr == 0) {
          lastError_.store(0);
          return true;
        }
        err = (soErr != 0) ? soErr : getLastNetError();
      } else {
        err = getLastNetError();
      }
    }
    if (openedHere)
      closeSocket();
    lastError_.store(err);
    return false;
  }
  lastError_.store(0);
  return true;
}

bool TcpSocket::connectTo(const SockAddr &addr, int timeoutMs) {
  if (!addr.isValid() || timeoutMs < 0) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }
  const bool openedHere = !isValid();
  if (openedHere && !openSocket(addr.getFamily()))
    return false;

  const SocketHandle fd = fd_.load();
  bool wasNonBlocking = false;
#ifndef _WIN32
  if (!openedHere) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags != -1) {
      wasNonBlocking = (flags & O_NONBLOCK) != 0;
    }
  }
#endif

  auto restoreBlocking = [this, openedHere, wasNonBlocking]() {
    if (!openedHere && !wasNonBlocking) {
      setNonBlocking(false);
    } else if (openedHere) {
      setNonBlocking(false);
    }
  };

  auto failConnect = [this, openedHere, &restoreBlocking](int err) {
    if (openedHere)
      closeSocket();
    else
      restoreBlocking();
    lastError_.store(err);
    return false;
  };

  if (!wasNonBlocking && !setNonBlocking(true))
    return failConnect(lastError_.load());

  if (::connect(fd, addr.getPointerAddr(), addr.getAddrSize()) == 0) {
    if (!wasNonBlocking && !setNonBlocking(false)) {
      lastError_.store(0);
      return true;
    }
    lastError_.store(0);
    return true;
  }

  int err = getLastNetError();
  if (!netIsInProgress(err))
    return failConnect(err);

  const int waitRes = netWaitConnect(fd, timeoutMs);
  if (waitRes == 0)
    return failConnect(NET_ERR_TIMEDOUT);
  if (waitRes < 0)
    return failConnect(getLastNetError());

  int soErr = 0;
  if (!netGetSocketError(fd, soErr))
    return failConnect(getLastNetError());
  if (soErr != 0)
    return failConnect(soErr);

  if (!wasNonBlocking) {
    (void)setNonBlocking(false);
  }

  lastError_.store(0);
  return true;
}

bool TcpSocket::setNoDelay(bool enable) {
  const SocketHandle fd = fd_.load();
  if (fd == INVALID_SOCK) {
    lastError_.store(NET_ERR_BADF);
    return false;
  }
  if (!netSetNoDelay(fd, enable)) {
    lastError_.store(getLastNetError());
    return false;
  }
  lastError_.store(0);
  return true;
}

bool TcpSocket::createListener(std::uint16_t port, int backlog) {
  if (backlog < 0) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }
  if (!openSocket(AF_INET))
    return false;

  auto closeWithError = [this](int err) {
    closeSocket();
    lastError_.store(err);
    return false;
  };

  const SocketHandle fd = fd_.load();
  if (!netSetTcpExclusiveAddr(fd, true))
    return closeWithError(getLastNetError());

  SockAddr bindAddr = SockAddr::any(port, AF_INET);
  if (::bind(fd, bindAddr.getPointerAddr(), bindAddr.getAddrSize()) ==
      SOCK_ERROR) {
    return closeWithError(getLastNetError());
  }
  if (::listen(fd, backlog) == SOCK_ERROR)
    return closeWithError(getLastNetError());

  lastError_.store(0);
  return true;
}

TcpSocket TcpSocket::acceptClient(SockAddr &addr) {
  addr = SockAddr();
  const SocketHandle fd = fd_.load();
  if (fd == INVALID_SOCK) {
    lastError_.store(NET_ERR_BADF);
    return TcpSocket{};
  }

  for (;;) {
    SockAddr peer;
    SockLen len = peer.getStorageSize();
    SocketHandle clientFd = ::accept(fd, peer.getPointerAddr(), &len);
    if (clientFd != INVALID_SOCK) {
      netConfigureSocketDefaults(clientFd, false);
      TcpSocket client;
      client.fd_.store(clientFd);
      client.lastError_.store(0);
      addr = peer;
      lastError_.store(0);
      return client;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_.store(err);
    return TcpSocket{};
  }
}

bool TcpSocket::sendAll(const void *buf, std::size_t bytes) const {
  const SocketHandle fd = fd_.load();
  if (fd == INVALID_SOCK) {
    lastError_.store(NET_ERR_BADF);
    return false;
  }
  if (bytes == 0) {
    lastError_.store(0);
    return true;
  }
  if (buf == nullptr) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }

  const auto *ptr = static_cast<const std::uint8_t *>(buf);
  std::size_t sent = 0;
  while (sent < bytes) {
    NetResult n = netSend(fd, ptr + sent, bytes - sent);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      lastError_.store(0);
      return false;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_.store(err);
    return false;
  }

  lastError_.store(0);
  return true;
}

bool TcpSocket::recvAll(void *buf, std::size_t bytes) const {
  const SocketHandle fd = fd_.load();
  if (fd == INVALID_SOCK) {
    lastError_.store(NET_ERR_BADF);
    return false;
  }
  if (bytes == 0) {
    lastError_.store(0);
    return true;
  }
  if (buf == nullptr) {
    lastError_.store(NET_ERR_INVAL);
    return false;
  }

  auto *ptr = static_cast<std::uint8_t *>(buf);
  std::size_t received = 0;
  while (received < bytes) {
    NetResult n = netRecv(fd, ptr + received, bytes - received);
    if (n > 0) {
      received += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      // Clean peer close (EOF): keep lastError_ = 0 so callers distinguish EOF.
      lastError_.store(0);
      return false;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_.store(err);
    return false;
  }

  lastError_.store(0);
  return true;
}

NetResult TcpSocket::recvSome(void *buf, std::size_t bytes,
                              int &outError) const {
  const SocketHandle fd = fd_.load();
  if (fd == INVALID_SOCK) {
    outError = NET_ERR_BADF;
    return SOCK_ERROR;
  }
  if (bytes == 0) {
    outError = 0;
    return 0;
  }
  if (buf == nullptr) {
    outError = NET_ERR_INVAL;
    return SOCK_ERROR;
  }

  for (;;) {
    const NetResult n = netRecv(fd, buf, bytes);
    if (n >= 0) {
      outError = 0;
      return n;
    }
    const int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    outError = err;
    return SOCK_ERROR;
  }
}
