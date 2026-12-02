#pragma once
#include "protocol/ByteOP.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

inline constexpr std::uint8_t PROTOCOL_MAGIC_0 = 'S';
inline constexpr std::uint8_t PROTOCOL_MAGIC_1 = 'C';
inline constexpr std::uint8_t PROTOCOL_VERSION = 0x01;
inline constexpr std::size_t PACKET_HEADER_SIZE = 8;
inline constexpr std::uint32_t MAX_PACKET_PAYLOAD_SIZE = 1024 * 1024; // 1 MB

enum class PacketType : std::uint8_t {
  Discovery = 0x01,
  // Chừa sẵn cho giai đoạn TCP:
  ChatMessage = 0x10,
  FileMeta = 0x20,
  FileChunk = 0x21,
  FileAck = 0x22,
};

struct PacketHeader {
  std::uint8_t version = PROTOCOL_VERSION;
  PacketType type = PacketType::Discovery;
  std::uint32_t payloadLength = 0;
};

class Packet {
public:
  virtual ~Packet() = default;

  virtual PacketType getType() const noexcept = 0;
  virtual void encodePayload(ByteWrite &out) const = 0;
  virtual bool decodePayload(ByteRead &in) = 0;

  // Wire format: Magic(2B:'S','C') | Version(1B) | Type(1B) | PayloadLen(4B,
  // BE) | Payload(NB)
  std::vector<std::uint8_t> serialize() const;

  static void encodeHeader(ByteWrite &out, PacketType type,
                           std::uint32_t payloadLength);
  static bool decodeHeader(ByteRead &in, PacketHeader &outHeader);
  static bool isValidPacketType(std::uint8_t raw) noexcept;
};
