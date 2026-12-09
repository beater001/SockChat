#include "protocol/Packet.hpp"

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

std::vector<std::uint8_t> Packet::serialize() const {
  std::vector<std::uint8_t> out;
  if (!serializeTo(out)) {
    return {};
  }
  return out;
}

void Packet::encodeHeader(ByteWrite &out, PacketType type,
                          std::uint32_t payloadLength) {
  out.writeU8(PROTOCOL_MAGIC_0);
  out.writeU8(PROTOCOL_MAGIC_1);
  out.writeU8(PROTOCOL_VERSION);
  out.writeU8(static_cast<std::uint8_t>(type));
  out.writeU32(payloadLength);
}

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
