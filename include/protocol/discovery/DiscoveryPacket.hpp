#pragma once
#include "protocol/Packet.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

inline constexpr std::size_t DISCOVERY_NAME_SIZE = 32;
inline constexpr std::size_t DISCOVERY_PAYLOAD_MIN_SIZE = 9;
inline constexpr std::size_t DISCOVERY_PAYLOAD_MAX_SIZE =
    2 + DISCOVERY_NAME_SIZE + 2 + 1 + 4; // 41 bytes
inline constexpr std::size_t DISCOVERY_PACKET_MAX_SIZE =
    PACKET_HEADER_SIZE + DISCOVERY_PAYLOAD_MAX_SIZE; // 49 bytes
inline constexpr std::uint16_t DEFAULT_DISCOVERY_PORT = 45454;

static_assert(DISCOVERY_PAYLOAD_MAX_SIZE <= MAX_PACKET_PAYLOAD_SIZE,
              "Discovery payload exceeds MAX_PACKET_PAYLOAD_SIZE");

enum class PeerStatus : std::uint8_t {
  Offline = 0x00,
  Online = 0x01,
  Away = 0x02,
};

inline const char *peerStatusToString(PeerStatus status) noexcept {
  switch (status) {
  case PeerStatus::Online:
    return "online";
  case PeerStatus::Away:
    return "away";
  case PeerStatus::Offline:
  default:
    return "offline";
  }
}

// Wire format Payload:
// Name(2B len + <=32B) | TcpPort(2B, BE) | Status(1B) | PeerId(4B, BE)
class DiscoveryPacket : public Packet {
public:
  std::string name;
  std::uint16_t tcpPort = 0;
  PeerStatus status = PeerStatus::Online;
  std::uint32_t peerId = 0;

  PacketType getType() const noexcept override { return PacketType::Discovery; }
  void encodePayload(ByteWrite &out) const override;
  bool decodePayload(ByteRead &in) override;
};