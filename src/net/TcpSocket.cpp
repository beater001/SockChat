#include "net/TcpSocket.hpp"
#include <cstdint>

// ============================================================================
// TcpSocket — Giao tiếp hướng kết nối tin cậy (TCP - SOCK_STREAM)
// ============================================================================
// Hai câu hỏi giảng viên cực hay hỏi ở file này:
// 1. "Làm sao giới hạn timeout 5 giây cho hàm connect() khi hàm connect() mặc định
//     của hệ điều hành có thể treo tới 21-75 giây?" -> Xem connectTo(addr, timeoutMs).
// 2. "Tại sao không gọi thẳng send()/recv() 1 lần mà phải viết vòng lặp sendAll/recvAll?"
//     -> Vì TCP là dòng byte (byte-stream): 1 lệnh send(1000 byte) có thể chỉ mới đẩy
//        được 400 byte vào bộ đệm card mạng, và 1 lệnh recv(1000 byte) có thể mới nhận
//        được 300 byte đầu. Vòng lặp while đảm bảo gửi/nhận ĐỦ 100% số byte yêu cầu!

bool TcpSocket::openSocket(int family) {
  return openRawSocket(SOCK_STREAM, IPPROTO_TCP, family);
}

// Kết nối TCP chặn mặc định của hệ điều hành (không giới hạn thời gian chờ riêng).
bool TcpSocket::connectTo(const SockAddr &addr) {
  if (!addr.isValid()) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  const bool openedHere = !isValid();
  if (openedHere && !openSocket(addr.getFamily()))
    return false;

  if (::connect(fd_, addr.getPointerAddr(), addr.getAddrSize()) == SOCK_ERROR) {
    int err = getLastNetError();
    if (openedHere)
      closeSocket();
    lastError_ = err;
    return false;
  }
  lastError_ = 0;
  return true;
}

// Kỹ thuật kết nối TCP có giới hạn thời gian chờ (timeoutMs):
// Bước 1: Chuyển tạm socket sang chế độ Non-blocking.
// Bước 2: Gọi ::connect() -> hàm trả về ngay lập tức với mã EINPROGRESS / WSAEWOULDBLOCK.
// Bước 3: Dùng select()/poll() (netWaitConnect) chờ socket sẵn sàng ghi trong timeoutMs.
// Bước 4: Đọc SO_ERROR bằng getsockopt để kiểm tra kết nối thật sự thành công hay bị từ chối.
// Bước 5: Trả socket về lại chế độ Blocking bình thường để gửi/nhận dữ liệu dễ dàng.
bool TcpSocket::connectTo(const SockAddr &addr, int timeoutMs) {
  if (!addr.isValid() || timeoutMs < 0) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
  const bool openedHere = !isValid();
  if (openedHere && !openSocket(addr.getFamily()))
    return false;

  auto failConnect = [this, openedHere](int err) {
    if (openedHere)
      closeSocket();
    else
      setNonBlocking(false);
    lastError_ = err;
    return false;
  };

  if (!setNonBlocking(true))
    return failConnect(lastError_);

  if (::connect(fd_, addr.getPointerAddr(), addr.getAddrSize()) == 0) {
    if (!setNonBlocking(false))
      return failConnect(lastError_);
    lastError_ = 0;
    return true;
  }

  int err = getLastNetError();
  if (!netIsInProgress(err))
    return failConnect(err);

  const int waitRes = netWaitConnect(fd_, timeoutMs);
  if (waitRes == 0)
    return failConnect(NET_ERR_TIMEDOUT);
  if (waitRes < 0)
    return failConnect(getLastNetError());

  int soErr = 0;
  if (!netGetSocketError(fd_, soErr))
    return failConnect(getLastNetError());
  if (soErr != 0)
    return failConnect(soErr);

  if (!setNonBlocking(false))
    return failConnect(lastError_);

  lastError_ = 0;
  return true;
}

// Bật TCP_NODELAY (tắt thuật toán Nagle) để các gói tin nhỏ gửi đi ngay lập tức không bị gom trễ.
bool TcpSocket::setNoDelay(bool enable) {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (!netSetNoDelay(fd_, enable)) {
    lastError_ = getLastNetError();
    return false;
  }
  lastError_ = 0;
  return true;
}

// Mở cổng lắng nghe TCP ở vai trò Server: socket() -> SO_REUSEADDR -> bind(0.0.0.0:port) -> listen().
bool TcpSocket::createListener(std::uint16_t port, int backlog) {
  if (backlog < 0) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }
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
  if (::listen(fd_, backlog) == SOCK_ERROR)
    return closeWithError(getLastNetError());

  lastError_ = 0;
  return true;
}

// Chấp nhận 1 khách kết nối vào cổng Listener, trả về 1 TcpSocket MỚI dành riêng cho khách đó
// và ghi địa chỉ IP:port của khách vào tham số `addr`. (Tự thử lại nếu bị ngắt bởi tín hiệu EINTR).
TcpSocket TcpSocket::acceptClient(SockAddr &addr) {
  addr = SockAddr();
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return TcpSocket{};
  }

  for (;;) {
    SockAddr peer;
    SockLen len = peer.getStorageSize();
    SocketHandle clientFd = ::accept(fd_, peer.getPointerAddr(), &len);
    if (clientFd != INVALID_SOCK) {
      TcpSocket client;
      client.fd_ = clientFd;
      client.lastError_ = 0;
      addr = peer;
      lastError_ = 0;
      return client;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return TcpSocket{};
  }
}

// Đảm bảo đẩy hết ĐỦ `bytes` byte ra mạng (xử lý hiện tượng partial send của TCP).
bool TcpSocket::sendAll(const void *buf, std::size_t bytes) const {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (bytes == 0) {
    lastError_ = 0;
    return true;
  }
  if (buf == nullptr) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }

  const auto *ptr = static_cast<const std::uint8_t *>(buf);
  std::size_t sent = 0;
  while (sent < bytes) {
    NetResult n = netSend(fd_, ptr + sent, bytes - sent);
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      lastError_ = 0;
      return false;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return false;
  }

  lastError_ = 0;
  return true;
}

// Đảm bảo đọc về ĐỦ `bytes` byte từ dòng TCP (xử lý hiện tượng mảnh gói / fragmentation).
// Lưu ý: nếu đối phương đóng kết nối lịch sự (recv trả về 0 - EOF), hàm đặt lastError_ = 0
// và trả về false để tầng trên phân biệt được "đóng sạch" với "đứt mạng đột ngột".
bool TcpSocket::recvAll(void *buf, std::size_t bytes) const {
  if (!isValid()) {
    lastError_ = NET_ERR_BADF;
    return false;
  }
  if (bytes == 0) {
    lastError_ = 0;
    return true;
  }
  if (buf == nullptr) {
    lastError_ = NET_ERR_INVAL;
    return false;
  }

  auto *ptr = static_cast<std::uint8_t *>(buf);
  std::size_t received = 0;
  while (received < bytes) {
    NetResult n = netRecv(fd_, ptr + received, bytes - received);
    if (n > 0) {
      received += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      // Clean peer close (EOF): keep lastError_ = 0 so callers distinguish EOF.
      lastError_ = 0;
      return false;
    }
    int err = getLastNetError();
    if (netIsInterrupted(err))
      continue;
    lastError_ = err;
    return false;
  }

  lastError_ = 0;
  return true;
}
