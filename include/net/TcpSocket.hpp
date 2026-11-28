#pragma once
#include "Socket.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
class TcpSocket : public Socket {

public:
  TcpSocket() noexcept = default;
  TcpSocket(TcpSocket &&) noexcept = default;
  TcpSocket &operator=(TcpSocket &&) noexcept = default;
  bool connectTo(const std::string &ip, std::uint16_t port);
  bool createListener(std::uint16_t port, int backlog);
  TcpSocket acceptClient(std::string &ip, std::uint16_t port);
  bool sendAll(const void *buf, std::size_t bytes) const;
  bool recvAll(void *buf, std::size_t bytes) const;
  bool openSocket() override;
};
