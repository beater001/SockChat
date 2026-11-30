#pragma once
#include "SockAddr.hpp"
#include "Socket.hpp"
#include <cstddef>
#include <cstdint>
class UdpSocket : public Socket {

public:
  UdpSocket() noexcept = default;
  UdpSocket(UdpSocket &&) noexcept = default;
  UdpSocket &operator=(UdpSocket &&) noexcept = default;
  bool setReuseAddr(bool enable) override;
  bool setBroadcast(bool enable);
  bool createListener(std::uint16_t port);
  bool openSocket(int family = AF_INET) override;
  bool bindAddr(const SockAddr &);
  NetResult recvFrom(SockAddr &addr, void *buf, std::size_t bytes) const;
  NetResult sendTo(const SockAddr &addr, const void *buf,
                   std::size_t bytes) const;
};
