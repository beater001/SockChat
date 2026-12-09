#include "protocol/chat/ChatPacket.hpp"

// TODO(Trọng): Implement ChatHelloPacket, ChatHelloAckPacket,
// ChatMessagePacket, and ChatByePacket.
// Tip: Extract static encodeHello/decodeHello helpers in an anonymous namespace
// so ChatHelloPacket and ChatHelloAckPacket share the same serialization logic.

void ChatHelloPacket::encodePayload(ByteWrite &out) const {
  // TODO(Trọng):
  // 1. out.writeU32(peerId)
  // 2. out.writeU16(tcpPort)
  // 3. Clamp name to DISCOVERY_NAME_SIZE bytes, then out.writeString(safeName)
  (void)out;
}

bool ChatHelloPacket::decodePayload(ByteRead &in) {
  // TODO(Trọng):
  // 1. Read peerId (U32), tcpPort (U16), name (readString(tmpName, DISCOVERY_NAME_SIZE))
  // 2. Reject if any read fails, tmpPeerId == 0, or in.remaining() != 0
  // 3. Assign fields and return true
  (void)in;
  return false;
}

void ChatHelloAckPacket::encodePayload(ByteWrite &out) const {
  // TODO(Trọng): Reuse hello encoder helper.
  (void)out;
}

bool ChatHelloAckPacket::decodePayload(ByteRead &in) {
  // TODO(Trọng): Reuse hello decoder helper.
  (void)in;
  return false;
}

void ChatMessagePacket::encodePayload(ByteWrite &out) const {
  // TODO(Trọng): out.writeString(text) (clamped to MAX_CHAT_MESSAGE_SIZE by ByteWrite).
  (void)out;
}

bool ChatMessagePacket::decodePayload(ByteRead &in) {
  // TODO(Trọng):
  // 1. in.readString(tmpText, MAX_CHAT_MESSAGE_SIZE)
  // 2. Check in.remaining() == 0
  // 3. Assign text and return true
  (void)in;
  return false;
}

void ChatByePacket::encodePayload(ByteWrite &out) const {
  // Empty payload (0 bytes).
  (void)out;
}

bool ChatByePacket::decodePayload(ByteRead &in) {
  // TODO(Trọng): return in.remaining() == 0;
  (void)in;
  return false;
}
