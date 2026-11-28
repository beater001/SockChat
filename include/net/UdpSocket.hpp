#pragma once
#include "Socket.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
class UdpSocket : public Socket {

public:
  UdpSocket() noexcept = default;
  UdpSocket(UdpSocket &&) noexcept = default;
  UdpSocket &operator=(UdpSocket &&) noexcept = default;
  bool setReuseAddr(bool enable) override;
  bool setBroadcast(bool enable);
  bool createListener(std::uint16_t port);
  bool openSocket() override;
  NetResult recvFrom(std::string &senderIp, std::uint16_t &senderPort,
                     void *buf, std::size_t bytes) const;
  NetResult sendTo(const std::string &ip, std::uint16_t port, const void *buf,
                   std::size_t bytes) const;
};
