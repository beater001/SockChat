#include "net/SockAddr.hpp"
#include <cstring>

namespace {

sockaddr_storage makeIpv4(std::uint32_t addrNetOrder, std::uint16_t port) {
  sockaddr_storage storage{};
  sockaddr_in sin{};
  sin.sin_family = AF_INET;
  sin.sin_port = htons(port);
  sin.sin_addr.s_addr = addrNetOrder;
  std::memcpy(&storage, &sin, sizeof(sin));
  return storage;
}

sockaddr_storage makeIpv6(const in6_addr &addr6, std::uint16_t port) {
  sockaddr_storage storage{};
  sockaddr_in6 sin6{};
  sin6.sin6_family = AF_INET6;
  sin6.sin6_port = htons(port);
  sin6.sin6_addr = addr6;
  std::memcpy(&storage, &sin6, sizeof(sin6));
  return storage;
}

bool tryParseIpv4(const std::string &ip, std::uint16_t port,
                  sockaddr_storage &out) {
  in_addr addr4{};
  if (::inet_pton(AF_INET, ip.c_str(), &addr4) != 1)
    return false;
  out = makeIpv4(addr4.s_addr, port);
  return true;
}

bool tryParseIpv6(const std::string &ip, std::uint16_t port,
                  sockaddr_storage &out) {
  in6_addr addr6{};
  if (::inet_pton(AF_INET6, ip.c_str(), &addr6) != 1)
    return false;
  out = makeIpv6(addr6, port);
  return true;
}

} // namespace

SockAddr::SockAddr() {
  std::memset(&addr, 0, sizeof(addr));
  addr.ss_family = AF_UNSPEC;
}

SockAddr::SockAddr(const std::string &ip, std::uint16_t port, int family)
    : SockAddr() {
  if (family == AF_INET) {
    tryParseIpv4(ip, port, addr);
    return;
  }
  if (family == AF_INET6) {
    tryParseIpv6(ip, port, addr);
    return;
  }
  if (family == AF_UNSPEC) {
    if (!tryParseIpv4(ip, port, addr))
      tryParseIpv6(ip, port, addr);
  }
}

SockAddr SockAddr::any(std::uint16_t port, int family) {
  SockAddr result;
  if (family == AF_INET) {
    result.addr = makeIpv4(htonl(INADDR_ANY), port);
  } else if (family == AF_INET6) {
    constexpr in6_addr kAny6 = IN6ADDR_ANY_INIT;
    result.addr = makeIpv6(kAny6, port);
  }
  return result;
}

SockAddr SockAddr::loopback(std::uint16_t port, int family) {
  SockAddr result;
  if (family == AF_INET) {
    result.addr = makeIpv4(htonl(INADDR_LOOPBACK), port);
  } else if (family == AF_INET6) {
    constexpr in6_addr kLoopback6 = IN6ADDR_LOOPBACK_INIT;
    result.addr = makeIpv6(kLoopback6, port);
  }
  return result;
}

SockAddr SockAddr::broadcast(std::uint16_t port) {
  SockAddr result;
  result.addr = makeIpv4(htonl(INADDR_BROADCAST), port);
  return result;
}

struct sockaddr *SockAddr::getPointerAddr() {
  return reinterpret_cast<struct sockaddr *>(&addr);
}

const struct sockaddr *SockAddr::getPointerAddr() const {
  return reinterpret_cast<const struct sockaddr *>(&addr);
}

std::string SockAddr::getIp() const {
  char buf[INET6_ADDRSTRLEN]{};
  if (addr.ss_family == AF_INET) {
    sockaddr_in sin{};
    std::memcpy(&sin, &addr, sizeof(sin));
    if (::inet_ntop(AF_INET, &sin.sin_addr, buf, sizeof(buf)) != nullptr)
      return buf;
    return "";
  }
  if (addr.ss_family == AF_INET6) {
    sockaddr_in6 sin6{};
    std::memcpy(&sin6, &addr, sizeof(sin6));
    if (::inet_ntop(AF_INET6, &sin6.sin6_addr, buf, sizeof(buf)) != nullptr)
      return buf;
    return "";
  }
  return "";
}

std::uint16_t SockAddr::getPort() const {
  if (addr.ss_family == AF_INET) {
    sockaddr_in sin{};
    std::memcpy(&sin, &addr, sizeof(sin));
    return ntohs(sin.sin_port);
  }
  if (addr.ss_family == AF_INET6) {
    sockaddr_in6 sin6{};
    std::memcpy(&sin6, &addr, sizeof(sin6));
    return ntohs(sin6.sin6_port);
  }
  return 0;
}

int SockAddr::getFamily() const { return static_cast<int>(addr.ss_family); }

SockLen SockAddr::getAddrSize() const {
  if (addr.ss_family == AF_INET)
    return static_cast<SockLen>(sizeof(sockaddr_in));
  if (addr.ss_family == AF_INET6)
    return static_cast<SockLen>(sizeof(sockaddr_in6));
  return 0;
}

SockLen SockAddr::getStorageSize() const {
  return static_cast<SockLen>(sizeof(addr));
}

bool SockAddr::isValid() const {
  return addr.ss_family == AF_INET || addr.ss_family == AF_INET6;
}
