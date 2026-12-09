#pragma once
#include "../platform/NetPlatform.hpp"
class Socket {
protected:
  SocketHandle fd_ = INVALID_SOCK;
  mutable int lastError_ = 0;
  Socket() noexcept = default;
  Socket(Socket &&) noexcept;
  Socket &operator=(Socket &&) noexcept;
  bool openRawSocket(int type, int protocol, int family = AF_INET);

public:
  virtual ~Socket() noexcept;
  Socket(const Socket &) noexcept = delete;
  Socket &operator=(const Socket &) noexcept = delete;
  bool isValid() const noexcept;
  virtual bool setReuseAddr(bool enable);
  bool setNonBlocking(bool enable);
  bool setRecvTimeoutMs(int timeoutMs);
  bool setSendTimeoutMs(int timeoutMs);
  int waitReadable(int timeoutMs) const noexcept;
  void shutdownSocket() noexcept;
  int lastError() const noexcept;
  SocketHandle nativeSocket() const noexcept;
  void closeSocket() noexcept;
  virtual bool openSocket(int family = AF_INET) = 0;
};
