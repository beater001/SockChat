#pragma once
#include "../platform/NetPlatform.hpp"
#include <cstdint>
#include <string>
class SockAddr {
private:
  struct sockaddr_storage addr{};

public:
  SockAddr();
  SockAddr(const std::string &ip, std::uint16_t port, int family = AF_INET);
  static SockAddr any(std::uint16_t port, int family = AF_INET);
  static SockAddr loopback(std::uint16_t port, int family = AF_INET);
  static SockAddr broadcast(std::uint16_t port, int family);
  struct sockaddr *getPointerAddr();
  const struct sockaddr *getPointerAddr() const;
  std::string getIp() const;
  std::uint16_t getPort() const;
  int getFamily() const;
  SockLen getAddrSize() const;
  SockLen getStorageSize() const;
  bool isValid() const;
};
