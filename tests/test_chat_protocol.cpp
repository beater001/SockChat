#include "platform/NetGuard.hpp"
#include "protocol/chat/ChatPacket.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

void expectTrue(bool cond, const std::string &msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

void testHelloAndAckPackets() {
    ChatHelloPacket hello;
    hello.peerId = 101;
    hello.tcpPort = 9001;
    hello.name = "Trong";

    ByteWrite out;
    hello.encodePayload(out);

    ByteRead in(out.buffer());
    ChatHelloPacket decodedHello;
    expectTrue(decodedHello.decodePayload(in), "ChatHelloPacket valid decode");
    expectTrue(decodedHello.peerId == 101, "ChatHelloPacket peerId");
    expectTrue(decodedHello.tcpPort == 9001, "ChatHelloPacket tcpPort");
    expectTrue(decodedHello.name == "Trong", "ChatHelloPacket name");

    // Kiểm tra ChatHelloAckPacket round-trip
    ChatHelloAckPacket ack;
    ack.peerId = 202;
    ack.tcpPort = 9002;
    ack.name = "Minh";

    ByteWrite ackOut;
    ack.encodePayload(ackOut);

    ByteRead ackIn(ackOut.buffer());
    ChatHelloAckPacket decodedAck;
    expectTrue(decodedAck.decodePayload(ackIn), "ChatHelloAckPacket valid decode");
    expectTrue(decodedAck.peerId == 202 && decodedAck.tcpPort == 9002 &&
                   decodedAck.name == "Minh",
               "ChatHelloAckPacket fields match");

    // Từ chối peerId == 0
    ChatHelloPacket zeroId;
    zeroId.peerId = 0;
    zeroId.tcpPort = 9003;
    zeroId.name = "Invalid";
    ByteWrite zeroOut;
    zeroId.encodePayload(zeroOut);
    ByteRead zeroIn(zeroOut.buffer());
    ChatHelloPacket decodedZero;
    expectTrue(!decodedZero.decodePayload(zeroIn),
               "ChatHelloPacket must reject peerId == 0");

    // Cắt tên vượt quá DISCOVERY_NAME_SIZE
    ChatHelloPacket longName;
    longName.peerId = 303;
    longName.tcpPort = 9004;
    longName.name = std::string(DISCOVERY_NAME_SIZE + 25, 'A');
    ByteWrite longOut;
    longName.encodePayload(longOut);
    ByteRead longIn(longOut.buffer());
    ChatHelloPacket decodedLong;
    expectTrue(decodedLong.decodePayload(longIn),
               "ChatHelloPacket truncated name decode");
    expectTrue(decodedLong.name.size() == DISCOVERY_NAME_SIZE,
               "ChatHelloPacket clamps name to DISCOVERY_NAME_SIZE");

    // Từ chối trailing bytes
    std::vector<std::uint8_t> trailingBuf = out.buffer();
    trailingBuf.push_back(0xAB);
    ByteRead trailingIn(trailingBuf);
    ChatHelloPacket decodedTrailing;
    expectTrue(!decodedTrailing.decodePayload(trailingIn),
               "ChatHelloPacket must reject trailing bytes");
}

void testChatMessagePacket() {
    // Round-trip chuỗi UTF-8 tiếng Việt
    ChatMessagePacket msg;
    msg.text = "Xin chào Trọng! Kiểm tra tiếng Việt UTF-8.";

    ByteWrite out;
    msg.encodePayload(out);

    ByteRead in(out.buffer());
    ChatMessagePacket decoded;
    expectTrue(decoded.decodePayload(in), "ChatMessagePacket UTF-8 decode");
    expectTrue(decoded.text == msg.text, "ChatMessagePacket UTF-8 text match");

    // Tin nhắn rỗng
    ChatMessagePacket emptyMsg;
    emptyMsg.text = "";
    ByteWrite emptyOut;
    emptyMsg.encodePayload(emptyOut);
    ByteRead emptyIn(emptyOut.buffer());
    ChatMessagePacket decodedEmpty;
    expectTrue(decodedEmpty.decodePayload(emptyIn),
               "ChatMessagePacket empty decode");
    expectTrue(decodedEmpty.text.empty(), "ChatMessagePacket empty text");

    // Kiểm tra gói tin bị cắt cụt (malformed)
    std::vector<std::uint8_t> truncated = out.buffer();
    if (!truncated.empty()) {
        truncated.pop_back();
    }
    ByteRead truncIn(truncated);
    ChatMessagePacket decodedTrunc;
    expectTrue(!decodedTrunc.decodePayload(truncIn),
               "ChatMessagePacket must reject truncated payload");

    // Kiểm tra trailing bytes
    std::vector<std::uint8_t> trailing = out.buffer();
    trailing.push_back(0x00);
    ByteRead trailingIn(trailing);
    expectTrue(!decodedTrunc.decodePayload(trailingIn),
               "ChatMessagePacket must reject trailing bytes");
}

void testChatByePacket() {
    ChatByePacket bye;
    ByteWrite out;
    bye.encodePayload(out);
    expectTrue(out.buffer().empty(), "ChatByePacket payload must be 0 bytes");

    ByteRead in(out.buffer());
    ChatByePacket decoded;
    expectTrue(decoded.decodePayload(in), "ChatByePacket empty decode");

    std::vector<std::uint8_t> nonEmpty = {0x01};
    ByteRead badIn(nonEmpty);
    expectTrue(!decoded.decodePayload(badIn),
               "ChatByePacket must reject trailing bytes");
}

} // namespace

int main() {
    NetGuard netGuard;
    if (!netGuard.ok) {
        return 1;
    }

    testHelloAndAckPackets();
    testChatMessagePacket();
    testChatByePacket();

    std::cout << "[PASS] All test_chat_protocol unit tests passed!\n";
    return 0;
}
