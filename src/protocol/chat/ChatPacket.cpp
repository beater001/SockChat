#include "protocol/chat/ChatPacket.hpp"

namespace {

void encodeHello(ByteWrite &out, std::uint32_t peerId, std::uint16_t tcpPort,
                 const std::string &name) {
  out.writeU32(peerId);
  out.writeU16(tcpPort);
  // Cắt tên tối đa 32 byte để gói tin luôn hợp lệ.
  out.writeString(name.size() > DISCOVERY_NAME_SIZE
                      ? name.substr(0, DISCOVERY_NAME_SIZE)
                      : name);
}

bool decodeHello(ByteRead &in, std::uint32_t &peerId, std::uint16_t &tcpPort,
                 std::string &name) {
  std::uint32_t tmpPeerId = 0;
  std::uint16_t tmpTcpPort = 0;
  std::string tmpName;

  if (!in.readU32(tmpPeerId) || !in.readU16(tmpTcpPort)) {
    return false;
  }
  if (!in.readString(tmpName, DISCOVERY_NAME_SIZE)) {
    return false;
  }
  if (tmpPeerId == 0 || in.remaining() != 0) {
    return false;
  }

  peerId = tmpPeerId;
  tcpPort = tmpTcpPort;
  name = tmpName;
  return true;
}

}

void ChatHelloPacket::encodePayload(ByteWrite &out) const {
  encodeHello(out, peerId, tcpPort, name);
}

bool ChatHelloPacket::decodePayload(ByteRead &in) {
  return decodeHello(in, peerId, tcpPort, name);
}

void ChatHelloAckPacket::encodePayload(ByteWrite &out) const {
  encodeHello(out, peerId, tcpPort, name);
}

bool ChatHelloAckPacket::decodePayload(ByteRead &in) {
  return decodeHello(in, peerId, tcpPort, name);
}

void ChatMessagePacket::encodePayload(ByteWrite &out) const {
  out.writeString(text); // ByteWrite tự cắt ở 65535 byte
}

bool ChatMessagePacket::decodePayload(ByteRead &in) {
  std::string tmpText;
  if (!in.readString(tmpText, MAX_CHAT_MESSAGE_SIZE)) {
    return false;
  }
  if (in.remaining() != 0) {
    return false;
  }
  text = tmpText;
  return true;
}

void ChatByePacket::encodePayload(ByteWrite &) const {
}

bool ChatByePacket::decodePayload(ByteRead &in) { return in.remaining() == 0; }
