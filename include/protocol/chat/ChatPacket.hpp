#pragma once
#include "protocol/Packet.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

inline constexpr std::size_t MAX_CHAT_MESSAGE_SIZE = 65535u;

// Wire format Payload for ChatHello (0x11) and ChatHelloAck (0x12):
// PeerId(4B, BE) | TcpPort(2B, BE) | Name(2B len + <=32B UTF-8)
//
// Sent immediately after a TCP chat connection is established so both endpoints
// know each other's peerId, listening TCP port, and display name (even when
// multiple instances share 127.0.0.1).
class ChatHelloPacket : public Packet {
public:
  std::uint32_t peerId = 0;
  std::uint16_t tcpPort = 0;
  std::string name;

  PacketType getType() const noexcept override { return PacketType::ChatHello; }
  // Encodes peerId, tcpPort, and name (clamped to DISCOVERY_NAME_SIZE).
  void encodePayload(ByteWrite &out) const override;
  // Decodes payload; returns false if truncated, peerId == 0, name > 32B,
  // or trailing bytes remain (in.remaining() != 0).
  bool decodePayload(ByteRead &in) override;
};

class ChatHelloAckPacket : public Packet {
public:
  std::uint32_t peerId = 0;
  std::uint16_t tcpPort = 0;
  std::string name;

  PacketType getType() const noexcept override {
    return PacketType::ChatHelloAck;
  }
  void encodePayload(ByteWrite &out) const override;
  bool decodePayload(ByteRead &in) override;
};

// Wire format Payload for ChatMessage (0x10):
// Text(2B len + UTF-8 bytes, <= 65535B)
class ChatMessagePacket : public Packet {
public:
  std::string text;

  PacketType getType() const noexcept override {
    return PacketType::ChatMessage;
  }
  // Encodes UTF-8 text via ByteWrite::writeString (clamped to 65535 bytes).
  void encodePayload(ByteWrite &out) const override;
  // Decodes UTF-8 text; returns false if truncated or trailing bytes remain.
  bool decodePayload(ByteRead &in) override;
};

// Wire format Payload for ChatBye (0x13): empty (0 bytes).
// Sent cleanly on /leave or graceful shutdown.
class ChatByePacket : public Packet {
public:
  PacketType getType() const noexcept override { return PacketType::ChatBye; }
  void encodePayload(ByteWrite &out) const override;
  // Returns true iff in.remaining() == 0.
  bool decodePayload(ByteRead &in) override;
};
