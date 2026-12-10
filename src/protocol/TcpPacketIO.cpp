#include "protocol/TcpPacketIO.hpp"
#include <algorithm>
#include <array>
#include <chrono>

// ============================================================================
// TcpPacketIO — Giải bài toán "Dính gói / Tách gói" trên dòng byte TCP
// ============================================================================
// Câu hỏi vấn đáp trọng tâm:
// "TCP khác UDP ở chỗ không có ranh giới bản tin. Làm sao bên nhận tách đúng từng gói?"
// -> Hàm recvPacket() thực hiện đúng quy trình Framing 3 bước:
//    1. Chờ dữ liệu đến theo từng lát nhỏ 200ms (để luôn kiểm tra được cờ `running`
//       khi người dùng thoát app, không bao giờ bị treo cứng ở hàm recv).
//    2. Đọc ĐỦ đúng 8 byte Header đầu tiên qua sock.recvAll(..., 8) -> gọi decodeHeader()
//       để biết chính xác gói này thuộc loại gì và phần ruột dài bao nhiêu byte (payloadLength).
//    3. Cấp phát mảng đúng bằng `payloadLength` và gọi tiếp sock.recvAll(..., payloadLength)
//       để hứng trọn vẹn phần ruột trước khi giao cho lớp con giải mã!

// Đóng gói đối tượng Packet thành mảng byte rồi đẩy toàn bộ qua kết nối TCP.
bool sendPacket(const TcpSocket &sock, const Packet &pkt) {
  std::vector<std::uint8_t> wire;
  if (!pkt.serializeTo(wire))
    return false;
  return sock.sendAll(wire.data(), wire.size());
}

// Đọc trọn vẹn 1 gói tin có khung (Header 8B + Payload) từ kết nối TCP.
// Hỗ trợ hủy sớm qua biến `running` và giới hạn tổng thời gian chờ `totalTimeoutMs`
// (nếu totalTimeoutMs == 0 thì chờ không giới hạn cho tới khi có tin nhắn hoặc tắt app).
RecvPacketStatus recvPacket(const TcpSocket &sock, PacketHeader &outHeader,
                            std::vector<std::uint8_t> &outPayload,
                            const std::atomic<bool> &running,
                            int totalTimeoutMs) {
  outPayload.clear();
  if (!sock.isValid())
    return RecvPacketStatus::SocketError;

  const bool hasDeadline = (totalTimeoutMs > 0);
  const auto deadline =
      hasDeadline
          ? std::chrono::steady_clock::now() +
                std::chrono::milliseconds(totalTimeoutMs)
          : std::chrono::steady_clock::time_point{};

  // Bước 1: Chờ tới khi socket có dữ liệu đến, chia nhỏ mỗi nhịp chờ tối đa 200ms
  // để vòng lặp kịp dừng ngay khi ứng dụng tắt (running == false).
  while (running.load()) {
    int sliceMs = 200;
    if (hasDeadline) {
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline)
        return RecvPacketStatus::Timeout;
      const auto rem =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
              .count();
      sliceMs = static_cast<int>(std::min<long long>(200, rem));
      if (sliceMs <= 0)
        sliceMs = 1;
    }

    const int wr = sock.waitReadable(sliceMs);
    if (wr > 0)
      break; // Đã có dữ liệu đến (hoặc đối phương vừa đóng kết nối)
    if (wr < 0)
      return running.load() ? RecvPacketStatus::SocketError
                            : RecvPacketStatus::Stopped;
  }

  if (!running.load())
    return RecvPacketStatus::Stopped;

  // Bước 2: Hứng đúng 8 byte Header cố định và kiểm tra tính hợp lệ của Header.
  std::array<std::uint8_t, PACKET_HEADER_SIZE> hdrBuf{};
  if (!sock.recvAll(hdrBuf.data(), hdrBuf.size())) {
    if (!running.load())
      return RecvPacketStatus::Stopped;
    return (sock.lastError() == 0) ? RecvPacketStatus::Closed
                                   : RecvPacketStatus::SocketError;
  }

  ByteRead hdrIn(hdrBuf.data(), hdrBuf.size());
  if (!Packet::decodeHeader(hdrIn, outHeader))
    return RecvPacketStatus::ProtocolError;

  // Bước 3: Đọc tiếp đúng `outHeader.payloadLength` byte phần ruột của gói tin
  // (với gói không có ruột như ChatBye thì payloadLength == 0, bỏ qua bước này).
  if (outHeader.payloadLength > 0) {
    outPayload.resize(outHeader.payloadLength);
    if (!sock.recvAll(outPayload.data(), outPayload.size())) {
      outPayload.clear();
      if (!running.load())
        return RecvPacketStatus::Stopped;
      return (sock.lastError() == 0) ? RecvPacketStatus::Closed
                                     : RecvPacketStatus::SocketError;
    }
  }

  return RecvPacketStatus::Ok;
}
