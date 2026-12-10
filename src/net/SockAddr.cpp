#include "net/SockAddr.hpp"
#include <cstring>

// ============================================================================
// SockAddr — Lớp bọc địa chỉ mạng (IP + Cổng) độc lập IPv4 / IPv6
// ============================================================================
// Ý tưởng cốt lõi:
// - Trong C thuần, địa chỉ socket phải thao tác trên struct sockaddr_in (IPv4)
//   hoặc sockaddr_in6 (IPv6) rất dễ nhầm thứ tự byte (Host vs Network Byte Order).
// - SockAddr gói gọn mọi thứ vào sockaddr_storage (đủ lớn cho cả IPv4 lẫn IPv6),
//   tự động gọi htons()/ntohs() cho số cổng và inet_pton()/inet_ntop() cho chuỗi IP.

namespace {

// Tạo cấu trúc địa chỉ IPv4: chú ý sin_port phải đổi sang Big-Endian bằng htons(port).
sockaddr_storage makeIpv4(std::uint32_t addrNetOrder, std::uint16_t port) {
  sockaddr_storage storage{};
  sockaddr_in sin{};
  sin.sin_family = AF_INET;
  sin.sin_port = htons(port);
  sin.sin_addr.s_addr = addrNetOrder;
  std::memcpy(&storage, &sin, sizeof(sin));
  return storage;
}

// Tạo cấu trúc địa chỉ IPv6 tương tự.
sockaddr_storage makeIpv6(const in6_addr &addr6, std::uint16_t port) {
  sockaddr_storage storage{};
  sockaddr_in6 sin6{};
  sin6.sin6_family = AF_INET6;
  sin6.sin6_port = htons(port);
  sin6.sin6_addr = addr6;
  std::memcpy(&storage, &sin6, sizeof(sin6));
  return storage;
}

// Chuyển chuỗi IP dạng chữ (ví dụ "192.168.1.10") sang dạng nhị phân 4 byte bằng inet_pton.
bool tryParseIpv4(const std::string &ip, std::uint16_t port,
                  sockaddr_storage &out) {
  in_addr addr4{};
  if (::inet_pton(AF_INET, ip.c_str(), &addr4) != 1)
    return false;
  out = makeIpv4(addr4.s_addr, port);
  return true;
}

// Chuyển chuỗi IPv6 (ví dụ "::1") sang dạng nhị phân 16 byte.
bool tryParseIpv6(const std::string &ip, std::uint16_t port,
                  sockaddr_storage &out) {
  in6_addr addr6{};
  if (::inet_pton(AF_INET6, ip.c_str(), &addr6) != 1)
    return false;
  out = makeIpv6(addr6, port);
  return true;
}

} // namespace

// Mặc định khởi tạo ở trạng thái chưa hợp lệ (AF_UNSPEC) để isValid() trả false.
SockAddr::SockAddr() {
  std::memset(&addr, 0, sizeof(addr));
  addr.ss_family = AF_UNSPEC;
}

// Phân tích chuỗi IP + port; nếu parse thất bại thì ss_family giữ nguyên AF_UNSPEC (không hợp lệ).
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

// Tạo địa chỉ lắng nghe trên TẤT CẢ card mạng của máy (0.0.0.0:port — INADDR_ANY).
// Dùng khi mở cổng Server (TCP Listener hoặc UDP Discovery Listener).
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

// Tạo địa chỉ nội bộ trên chính máy hiện tại (127.0.0.1:port — dùng nhiều cho test).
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

// Tạo địa chỉ quảng bá toàn mạng cục bộ (255.255.255.255:port).
SockAddr SockAddr::broadcast(std::uint16_t port) {
  SockAddr result;
  result.addr = makeIpv4(htonl(INADDR_BROADCAST), port);
  return result;
}

// Trả con trỏ kiểu sockaddr* để truyền trực tiếp vào các hàm hệ thống bind/connect/sendto/recvfrom.
struct sockaddr *SockAddr::getPointerAddr() {
  return reinterpret_cast<struct sockaddr *>(&addr);
}

const struct sockaddr *SockAddr::getPointerAddr() const {
  return reinterpret_cast<const struct sockaddr *>(&addr);
}

// Đổi ngược từ địa chỉ nhị phân sang chuỗi IP dễ đọc (dùng inet_ntop).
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

// Đọc số cổng và đổi từ Big-Endian trên mạng về thứ tự byte của CPU bằng ntohs().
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

// Kích thước thật của cấu trúc địa chỉ đang chứa (16 byte cho IPv4, 28 byte cho IPv6).
SockLen SockAddr::getAddrSize() const {
  if (addr.ss_family == AF_INET)
    return static_cast<SockLen>(sizeof(sockaddr_in));
  if (addr.ss_family == AF_INET6)
    return static_cast<SockLen>(sizeof(sockaddr_in6));
  return 0;
}

// Kích thước tối đa của vùng đệm sockaddr_storage (dùng khi truyền vào accept / recvfrom).
SockLen SockAddr::getStorageSize() const {
  return static_cast<SockLen>(sizeof(addr));
}

bool SockAddr::isValid() const {
  return addr.ss_family == AF_INET || addr.ss_family == AF_INET6;
}
