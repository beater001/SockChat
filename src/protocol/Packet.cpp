#include "protocol/Packet.hpp"

// ============================================================================
// Packet — Khung phong bì nhị phân 8-byte dùng chung cho toàn bộ UDP & TCP
// ============================================================================
// Cấu trúc Header cố định 8 byte trên dây mạng:
//   +---------+---------+---------+---------+-------------------------------+
//   | Byte 0  | Byte 1  | Byte 2  | Byte 3  | Byte 4 .. Byte 7 (Big-Endian) |
//   +---------+---------+---------+---------+-------------------------------+
//   |   'S'   |   'C'   | Version |  Type   |         PayloadLength         |
//   | (0x53)  | (0x43)  | (0x01)  | (1 byte)|   (uint32, tối đa 1 MB)       |
//   +---------+---------+---------+---------+-------------------------------+
//
// Tại sao cần trường Magic ('S','C') và giới hạn MAX_PACKET_PAYLOAD_SIZE (1 MB)?
// - Magic 'S','C' giúp loại bỏ ngay lập tức các gói tin lạ của phần mềm khác gửi nhầm cổng.
// - Giới hạn 1 MB chặn tấn công/lỗi cấp phát tràn RAM (ví dụ gói rác khai khống
//   PayloadLength = 4 GB sẽ bị decodeHeader từ chối ngay trước khi resize vector!).

// Đóng gói hoàn chỉnh 1 gói tin (Header 8 byte + Payload) vào vector `outBuf`.
// Quy trình: gọi hàm ảo encodePayload() của lớp con trước để biết chính xác độ dài ruột,
// kiểm tra không vượt 1 MB, sau đó ghi Header 8 byte rồi ghép phần ruột vào sau.
bool Packet::serializeTo(std::vector<std::uint8_t> &outBuf) const {
  outBuf.clear();
  ByteWrite payload;
  encodePayload(payload);

  if (payload.size() > MAX_PACKET_PAYLOAD_SIZE) {
    return false;
  }

  ByteWrite out;
  out.reserve(PACKET_HEADER_SIZE + payload.size());
  encodeHeader(out, getType(), static_cast<std::uint32_t>(payload.size()));
  out.writeBytes(payload.data(), payload.size());

  outBuf = out.buffer();
  return true;
}

// Hàm tiện ích trả trực tiếp mảng byte đã đóng gói (trả vector rỗng nếu vượt quá 1 MB).
std::vector<std::uint8_t> Packet::serialize() const {
  std::vector<std::uint8_t> out;
  if (!serializeTo(out)) {
    return {};
  }
  return out;
}

// Ghi đúng 8 byte Header theo chuẩn: 'S' (1B) | 'C' (1B) | Version (1B) | Type (1B) | Len (4B BE).
void Packet::encodeHeader(ByteWrite &out, PacketType type,
                          std::uint32_t payloadLength) {
  out.writeU8(PROTOCOL_MAGIC_0);
  out.writeU8(PROTOCOL_MAGIC_1);
  out.writeU8(PROTOCOL_VERSION);
  out.writeU8(static_cast<std::uint8_t>(type));
  out.writeU32(payloadLength);
}

// Kiểm tra mã byte `raw` có nằm trong danh sách 10 loại gói tin hợp lệ của SockChat hay không.
bool Packet::isValidPacketType(std::uint8_t raw) noexcept {
  switch (static_cast<PacketType>(raw)) {
  case PacketType::Discovery:
  case PacketType::ChatMessage:
  case PacketType::ChatHello:
  case PacketType::ChatHelloAck:
  case PacketType::ChatBye:
  case PacketType::FileMeta:
  case PacketType::FileChunk:
  case PacketType::FileAck:
  case PacketType::FileEnd:
  case PacketType::FileCancel:
    return true;
  }
  return false;
}

// Giải mã và xác thực 8 byte Header đầu tiên:
// Kiểm tra đủ 8 byte -> đúng chữ ký 'S','C' -> đúng Version 0x01 -> đúng loại gói hợp lệ
// -> độ dài Payload không vượt quá 1 MB. Sai bất kỳ bước nào sẽ từ chối gói ngay!
bool Packet::decodeHeader(ByteRead &in, PacketHeader &outHeader) {
  if (in.remaining() < PACKET_HEADER_SIZE) {
    return false;
  }

  std::uint8_t magic0 = 0;
  std::uint8_t magic1 = 0;
  std::uint8_t version = 0;
  std::uint8_t type = 0;
  std::uint32_t payloadLength = 0;

  if (!in.readU8(magic0) || !in.readU8(magic1) || !in.readU8(version) ||
      !in.readU8(type) || !in.readU32(payloadLength)) {
    return false;
  }

  if (magic0 != PROTOCOL_MAGIC_0 || magic1 != PROTOCOL_MAGIC_1) {
    return false;
  }

  if (version != PROTOCOL_VERSION) {
    return false;
  }

  if (!isValidPacketType(type)) {
    return false;
  }

  if (payloadLength > MAX_PACKET_PAYLOAD_SIZE) {
    return false;
  }

  outHeader.version = version;
  outHeader.type = static_cast<PacketType>(type);
  outHeader.payloadLength = payloadLength;

  return true;
}
