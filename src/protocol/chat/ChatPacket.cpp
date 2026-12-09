#include "protocol/chat/ChatPacket.hpp"

#include <utility>

namespace {

constexpr std::size_t kMaxHelloNameBytes = DISCOVERY_NAME_SIZE;

void encodeHelloPayload(ByteWrite &out, std::uint32_t peerId,
                        std::uint16_t tcpPort, const std::string &name) {
    out.writeU32(peerId);
    out.writeU16(tcpPort);
    std::string safeName = name.substr(0, kMaxHelloNameBytes);
    out.writeString(safeName);
}

bool decodeHelloPayload(ByteRead &in, std::uint32_t &outPeerId,
                        std::uint16_t &outTcpPort, std::string &outName) {
    std::uint32_t tmpPeerId = 0;
    std::uint16_t tmpTcpPort = 0;
    std::string tmpName;

    if (!in.readU32(tmpPeerId) || !in.readU16(tmpTcpPort) ||
        !in.readString(tmpName, kMaxHelloNameBytes)) {
        return false;
    }
    if (tmpPeerId == 0 || in.remaining() != 0) {
        return false;
    }

    outPeerId = tmpPeerId;
    outTcpPort = tmpTcpPort;
    outName = std::move(tmpName);
    return true;
}

} // namespace

void ChatHelloPacket::encodePayload(ByteWrite &out) const {
    encodeHelloPayload(out, peerId, tcpPort, name);
}

bool ChatHelloPacket::decodePayload(ByteRead &in) {
    return decodeHelloPayload(in, peerId, tcpPort, name);
}

void ChatHelloAckPacket::encodePayload(ByteWrite &out) const {
    encodeHelloPayload(out, peerId, tcpPort, name);
}

bool ChatHelloAckPacket::decodePayload(ByteRead &in) {
    return decodeHelloPayload(in, peerId, tcpPort, name);
}

void ChatMessagePacket::encodePayload(ByteWrite &out) const {
    out.writeString(text);
}

bool ChatMessagePacket::decodePayload(ByteRead &in) {
    std::string tmpText;
    if (!in.readString(tmpText, MAX_CHAT_MESSAGE_SIZE)) {
        return false;
    }
    if (in.remaining() != 0) {
        return false;
    }
    text = std::move(tmpText);
    return true;
}

void ChatByePacket::encodePayload(ByteWrite &out) const {
    (void)out;
}

bool ChatByePacket::decodePayload(ByteRead &in) {
    return in.remaining() == 0;
}
