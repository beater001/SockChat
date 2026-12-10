#include "protocol/chat/ChatPacket.hpp"

#include <utility>

// ============================================================================
// ChatPacket — Bộ 4 gói tin phục vụ phiên trò chuyện qua TCP
// ============================================================================
// 1. ChatHello    (0x11): Gói bắt tay đầu tiên người gọi gửi tới để xưng danh
//                         (PeerId 4B | TcpPort 2B | Name <= 32B).
// 2. ChatHelloAck (0x12): Gói người nhận trả lời lại để xác nhận đồng ý kết nối
//                         (dùng chung cấu trúc Payload với ChatHello).
// 3. ChatMessage  (0x10): Gói chứa nội dung tin nhắn văn bản UTF-8 (2B len + chuỗi <= 65535B).
// 4. ChatBye      (0x13): Gói rỗng (0 byte payload) báo rời phòng lịch sự (/leave hoặc thoát app).

namespace {

constexpr std::size_t kMaxHelloNameBytes = DISCOVERY_NAME_SIZE;

// Hàm dùng chung để đóng gói danh thiếp cho cả ChatHello lẫn ChatHelloAck.
void encodeHelloPayload(ByteWrite &out, std::uint32_t peerId,
                        std::uint16_t tcpPort, const std::string &name) {
    out.writeU32(peerId);
    out.writeU16(tcpPort);
    std::string safeName = name.substr(0, kMaxHelloNameBytes);
    out.writeString(safeName);
}

// Hàm dùng chung để giải mã danh thiếp: bắt buộc peerId != 0, tên <= 32 byte,
// và không được thừa byte rác nào ở cuối (in.remaining() == 0).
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

// Đóng gói tin nhắn chat UTF-8 (hỗ trợ đầy đủ tiếng Việt có dấu và emoji, tối đa 65535 byte).
void ChatMessagePacket::encodePayload(ByteWrite &out) const {
    out.writeString(text);
}

// Giải mã tin nhắn chat và kiểm tra gói không bị cắt cụt hay thừa byte lạ ở cuối.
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

// Gói tạm biệt ChatBye chỉ cần 8 byte Header (Type = 0x13, PayloadLength = 0), không có ruột.
void ChatByePacket::encodePayload(ByteWrite &out) const {
    (void)out;
}

bool ChatByePacket::decodePayload(ByteRead &in) {
    return in.remaining() == 0;
}
