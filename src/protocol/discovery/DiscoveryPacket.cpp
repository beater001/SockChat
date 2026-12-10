#include "protocol/discovery/DiscoveryPacket.hpp"
#include <utility>

// ============================================================================
// DiscoveryPacket (PacketType::Discovery = 0x01) — Gói tin điểm danh qua UDP
// ============================================================================
// Cấu trúc phần Payload (biến thiên từ 9 đến 41 byte; cộng Header 8B là 17..49 byte):
//   [ Name: 2B độ dài + tối đa 32B UTF-8 ]
//   [ TcpPort: 2B Big-Endian (cổng TCP đang mở chờ người khác kết nối vào) ]
//   [ Status:  1B (0x00 = Offline, 0x01 = Online, 0x02 = Away) ]
//   [ PeerId:  4B Big-Endian (mã định danh ngẫu nhiên chống nhận nhầm gói của chính mình) ]

void DiscoveryPacket::encodePayload(ByteWrite &out) const {
  // Giới hạn tên tối đa 32 byte để gói UDP luôn gọn nhẹ, sau đó ghi [2B độ dài + chuỗi]
  const std::string safeName = (name.size() > DISCOVERY_NAME_SIZE)
                                   ? name.substr(0, DISCOVERY_NAME_SIZE)
                                   : name;
  out.writeString(safeName);

  // Ghi lần lượt đúng thứ tự quy ước: TcpPort (2B) -> Status (1B) -> PeerId (4B)
  out.writeU16(tcpPort);
  out.writeU8(static_cast<std::uint8_t>(status));
  out.writeU32(peerId);
}

bool DiscoveryPacket::decodePayload(ByteRead &in) {
  // Giải mã vào các biến tạm trước: nếu gói tin bị lỗi ở giữa chừng thì dữ liệu
  // của object DiscoveryPacket hiện tại vẫn nguyên vẹn, không bị ghi bẩn một nửa.
  std::string decodedName;
  std::uint16_t decodedPort = 0;
  std::uint8_t rawStatus = 0;
  std::uint32_t decodedPeerId = 0;

  // Đọc đúng thứ tự đã ghi ở encodePayload
  if (!in.readString(decodedName, DISCOVERY_NAME_SIZE))
    return false;
  if (!in.readU16(decodedPort))
    return false;
  if (!in.readU8(rawStatus))
    return false;
  if (!in.readU32(decodedPeerId))
    return false;

  // Chỉ chấp nhận đúng 3 giá trị trạng thái đã định nghĩa (0x00, 0x01, 0x02)
  if (rawStatus != static_cast<std::uint8_t>(PeerStatus::Offline) &&
      rawStatus != static_cast<std::uint8_t>(PeerStatus::Online) &&
      rawStatus != static_cast<std::uint8_t>(PeerStatus::Away)) {
    return false;
  }

  name = std::move(decodedName);
  tcpPort = decodedPort;
  status = static_cast<PeerStatus>(rawStatus);
  peerId = decodedPeerId;
  return true;
}
