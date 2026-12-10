#include "net/UdpSocket.hpp"
#include "net/SockAddr.hpp"
#include "platform/NetPlatform.hpp"
#include <cstdint>

// ============================================================================
// UdpSocket — Giao tiếp không kết nối theo từng bức điện (UDP - SOCK_DGRAM)
// ============================================================================
// Khác biệt cốt lõi với TCP khi giải thích vấn đáp:
// - UDP giữ nguyên ranh giới từng bức điện (Datagram): 1 lệnh sendTo(40 byte)
//   bên kia gọi 1 lệnh recvFrom() sẽ nhận trọn vẹn đúng 40 byte đó (hoặc mất hẳn,
//   chứ không bao giờ bị dính 2 gói làm 1 như TCP).
// - Dùng riêng cho DiscoveryService: bật cờ SO_BROADCAST để phát loa 1 gói cho
//   toàn mạng LAN, và bật SO_REUSEADDR / SO_REUSEPORT để mở được nhiều cửa sổ
//   SockChat trên cùng 1 máy cùng nghe cổng UDP 45454.

namespace {

template <typename Fn>
bool runUdpOption(SocketHandle fd, int &lastError, Fn fn) {
  if (fd == INVALID_SOCK) {
    lastError = NET_ERR_BADF;
    return false;
  }
  if (!fn(fd)) {
    lastError = getLastNetError();
    return false;
  }
  lastError = 0;
  return true;
}

} // namespace

bool UdpSocket::openSocket(int family) {
  return openRawSocket(SOCK_DGRAM, IPPROTO_UDP, family);
}

// Bật SO_REUSEADDR (kèm SO_REUSEPORT trên Linux/macOS) để nhiều tiến trình trên cùng máy
// có thể cùng bind vào cổng UDP 45454 khi demo nhiều cửa sổ.
bool UdpSocket::setReuseAddr(bool enable) {
  return runUdpOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetUdpReuseAddr(s, enable);
  });
}

// Xin phép hệ điều hành cho gửi gói tin tới địa chỉ Broadcast (ví dụ 255.255.255.255).
// Nếu quên bật cờ SO_BROADCAST này, lệnh sendTo() sẽ bị từ chối với lỗi EACCES!
bool UdpSocket::setBroadcast(bool enable) {
  return runUdpOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetBroadcast(s, enable);
  });
}

// Mở socket UDP, bật chia sẻ cổng và gắn vào 0.0.0.0:port để lắng nghe mọi gói Discovery.
bool UdpSocket::createListener(std::uint16_t port) {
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

  lastError_ = 0;
  return true;
}

// Nhận 1 gói UDP và tự động lấy luôn địa chỉ IP:port của máy người gửi ghi vào `addr`.
// (Chính nhờ `addr.getIp()` này mà DiscoveryService biết được IP thật của bạn trên LAN
// mà người gửi không cần tự tra IP của chính họ!).
NetResult UdpSocket::recvFrom(SockAddr &addr, void *buf,
                              std::size_t bytes) const {
  addr = SockAddr();
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return SOCK_ERROR;
  }
  if (bytes > 0 && buf == nullptr) {
    lastError_ = NET_ERR_INVAL;
    return SOCK_ERROR;
  }

  for (;;) {
    SockAddr sender;
    SockLen len = sender.getStorageSize();
    NetResult n = netRecvFrom(fd_, buf, bytes, sender.getPointerAddr(), &len);
    if (n != SOCK_ERROR) {
      addr = sender;
      lastError_ = 0;
      return n;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return SOCK_ERROR;
  }
}

// Gửi 1 gói UDP tới địa chỉ đích `addr` (có thể là unicast hoặc broadcast).
NetResult UdpSocket::sendTo(const SockAddr &addr, const void *buf,
                            std::size_t bytes) const {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return SOCK_ERROR;
  }
  if (!addr.isValid() || (bytes > 0 && buf == nullptr)) {
    lastError_ = NET_ERR_INVAL;
    return SOCK_ERROR;
  }

  for (;;) {
    NetResult n =
        netSendTo(fd_, buf, bytes, addr.getPointerAddr(), addr.getAddrSize());
    if (n != SOCK_ERROR) {
      lastError_ = 0;
      return n;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return SOCK_ERROR;
  }
}

// Gắn socket UDP đang mở vào một địa chỉ cụ thể.
bool UdpSocket::bindAddr(const SockAddr &addr) {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (!addr.isValid()) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  if (::bind(fd_, addr.getPointerAddr(), addr.getAddrSize()) == SOCK_ERROR) {
    lastError_ = getLastNetError();
    return false;
  }
  lastError_ = 0;
  return true;
}
