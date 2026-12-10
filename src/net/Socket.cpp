#include "net/Socket.hpp"

// ============================================================================
// Socket — Lớp cơ sở quản lý vòng đời Socket Handle (RAII, Move-only)
// ============================================================================
// Điểm ăn điểm khi vấn đáp:
// 1. Move-only (Cấm copy, chỉ cho phép std::move): Một file descriptor / SOCKET
//    của hệ điều hành không thể để 2 object cùng sở hữu (nếu cả 2 cùng đóng 1 fd_
//    sẽ gây lỗi double-close cực kỳ nguy hiểm trong đa luồng).
// 2. Phân biệt shutdownSocket() vs closeSocket():
//    - shutdownSocket(): Ngắt chiều đọc/ghi ngay lập tức để "đánh thức" luồng khác
//      đang nằm chờ trong recv()/accept(), nhưng CHƯA giải phóng số hiệu fd_.
//    - closeSocket(): Trả hẳn tài nguyên fd_ về cho hệ điều hành.

namespace {

// Hàm bọc dùng chung khi cài đặt các tùy chọn setsockopt/ioctlsocket/fcntl:
// kiểm tra socket hợp lệ trước, nếu lỗi thì lưu mã lỗi hệ điều hành vào lastError_.
template <typename Fn>
bool runSocketOption(SocketHandle fd, int &lastError, Fn fn) {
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

// Move constructor: chuyển quyền sở hữu socket sang object mới, đặt object cũ về INVALID_SOCK.
Socket::Socket(Socket &&other) noexcept
    : fd_(other.fd_), lastError_(other.lastError_) {
  other.fd_ = INVALID_SOCK;
  other.lastError_ = 0;
}

// Move assignment: đóng socket hiện tại (nếu có) trước khi nhận socket từ object khác.
Socket &Socket::operator=(Socket &&other) noexcept {
  if (this == &other)
    return *this;
  closeSocket();
  fd_ = other.fd_;
  lastError_ = other.lastError_;
  other.fd_ = INVALID_SOCK;
  other.lastError_ = 0;
  return *this;
}

// Destructor tự động đóng socket khi object ra khỏi phạm vi (tránh rò rỉ socket).
Socket::~Socket() noexcept { closeSocket(); }

// Tạo socket gốc từ hệ điều hành (SOCK_STREAM cho TCP, SOCK_DGRAM cho UDP).
// Kèm cấu hình mặc định (ví dụ tắt lỗi SIO_UDP_CONNRESET trên Windows UDP).
bool Socket::openRawSocket(int type, int protocol, int family) {
  if (family != AF_INET && family != AF_INET6) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  closeSocket();
  SocketHandle handle = ::socket(family, type, protocol);
  if (handle == INVALID_SOCK) {
    lastError_ = getLastNetError();
    return false;
  }
  netConfigureSocketDefaults(handle, type == SOCK_DGRAM);
  fd_ = handle;
  lastError_ = 0;
  return true;
}

bool Socket::isValid() const noexcept { return fd_ != INVALID_SOCK; }

// Bật/tắt SO_REUSEADDR (cho phép bind lại cổng vừa mới đóng còn ở trạng thái TIME_WAIT).
bool Socket::setReuseAddr(bool enable) {
  return runSocketOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetReuseAddr(s, enable);
  });
}

// Chuyển socket sang chế độ không chặn (Non-blocking) hoặc chặn (Blocking).
bool Socket::setNonBlocking(bool enable) {
  return runSocketOption(fd_, lastError_, [enable](SocketHandle s) {
    return netSetNonBlocking(s, enable);
  });
}

// Đặt thời gian chờ tối đa khi gọi recv / recvfrom (SO_RCVTIMEO).
bool Socket::setRecvTimeoutMs(int timeoutMs) {
  return runSocketOption(fd_, lastError_, [timeoutMs](SocketHandle s) {
    return netSetRecvTimeoutMs(s, timeoutMs);
  });
}

// Đặt thời gian chờ tối đa khi gọi send / sendto (SO_SNDTIMEO).
bool Socket::setSendTimeoutMs(int timeoutMs) {
  return runSocketOption(fd_, lastError_, [timeoutMs](SocketHandle s) {
    return netSetSendTimeoutMs(s, timeoutMs);
  });
}

// Chờ tối đa timeoutMs mili-giây xem socket có dữ liệu đến để đọc hay chưa
// (dùng select() trên Windows và poll() trên Linux).
// Trả về: 1 (có dữ liệu / đối phương đóng kết nối), 0 (hết giờ chờ), -1 (lỗi).
int Socket::waitReadable(int timeoutMs) const noexcept {
  if (fd_ == INVALID_SOCK) {
    lastError_ = NET_ERR_BADF;
    return -1;
  }
  const int res = netWaitReadable(fd_, timeoutMs);
  if (res < 0) {
    lastError_ = getLastNetError();
    return -1;
  }
  lastError_ = 0;
  return res;
}

// Ngắt luồng đọc/ghi 2 chiều (SD_BOTH / SHUT_RDWR) để đánh thức các luồng đang chờ đọc.
void Socket::shutdownSocket() noexcept {
  if (fd_ != INVALID_SOCK) {
    netShutdownSocket(fd_);
  }
}

int Socket::lastError() const noexcept { return lastError_; }

SocketHandle Socket::nativeSocket() const noexcept { return fd_; }

// Đóng hẳn socket và đặt fd_ về INVALID_SOCK để đảm bảo gọi nhiều lần vẫn an toàn (idempotent).
void Socket::closeSocket() noexcept {
  if (fd_ != INVALID_SOCK) {
    netCloseSocket(fd_);
    fd_ = INVALID_SOCK;
  }
}
