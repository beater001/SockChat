#pragma once
#include "SockAddr.hpp"
#include "Socket.hpp"
#include <cstddef>
#include <cstdint>
class TcpSocket : public Socket {

public:
  TcpSocket() noexcept = default;
  TcpSocket(TcpSocket &&) noexcept = default;
  TcpSocket &operator=(TcpSocket &&) noexcept = default;
  bool connectTo(const SockAddr &addr);
  bool connectTo(const SockAddr &addr, int timeoutMs);
  bool createListener(std::uint16_t port, int backlog);
  TcpSocket acceptClient(SockAddr &addr);
  bool setNoDelay(bool enable);
  bool sendAll(const void *buf, std::size_t bytes) const;
  bool recvAll(void *buf, std::size_t bytes) const;
  NetResult recvSome(void *buf, std::size_t bytes, int &outError) const;
  bool openSocket(int family = AF_INET) override;
};
