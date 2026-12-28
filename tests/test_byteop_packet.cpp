#include "net/SockAddr.hpp"
#include "net/TcpSocket.hpp"
#include "platform/NetGuard.hpp"
#include "protocol/ByteOP.hpp"
#include "protocol/Packet.hpp"
#include "protocol/TcpPacketIO.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #cond    \
                << "\n";                                                       \
      return false;                                                            \
    }                                                                          \
  } while (false)

std::uint16_t getBoundPort(const TcpSocket &sock) {
  SockAddr bound;
  SockLen len = bound.getStorageSize();
  if (::getsockname(sock.nativeSocket(), bound.getPointerAddr(), &len) ==
      SOCK_ERROR) {
    return 0;
  }
  return bound.getPort();
}

bool testByteOpU64SkipOffsetAndRollback() {
  ByteWrite out;
  out.writeU8(0xABu);
  out.writeU16(0x1234u);
  out.writeU32(0x89ABCDEFu);
  out.writeU64(0x0123456789ABCDEFull);
  out.writeString("SockChat");

  ByteRead in(out.buffer());
  CHECK(in.offset() == 0);
  CHECK(in.remaining() == out.size());

  std::uint8_t u8 = 0;
  std::uint16_t u16 = 0;
  std::uint32_t u32 = 0;
  std::uint64_t u64 = 0;
  std::string str;

  CHECK(in.readU8(u8) && u8 == 0xABu);
  CHECK(in.readU16(u16) && u16 == 0x1234u);
  CHECK(in.readU32(u32) && u32 == 0x89ABCDEFu);
  CHECK(in.offset() == 7);

  // Verify big-endian layout of U64 at offset 7..14
  CHECK(out.data()[7] == 0x01u);
  CHECK(out.data()[14] == 0xEFu);
  CHECK(in.readU64(u64) && u64 == 0x0123456789ABCDEFull);
  CHECK(in.offset() == 15);

  CHECK(in.readString(str) && str == "SockChat");
  CHECK(in.remaining() == 0);

  // Truncated U64 must fail and roll back offset_
  const std::uint8_t shortU64[6] = {1, 2, 3, 4, 5, 6};
  ByteRead shortIn(shortU64, sizeof(shortU64));
  std::uint64_t dummy64 = 99;
  CHECK(!shortIn.readU64(dummy64));
  CHECK(shortIn.offset() == 0);
  CHECK(shortIn.remaining() == 6);

  // skip() bounds check
  CHECK(shortIn.skip(4));
  CHECK(shortIn.offset() == 4);
  CHECK(shortIn.remaining() == 2);
  CHECK(!shortIn.skip(3));
  CHECK(shortIn.offset() == 4);

  std::cout << "[PASS] testByteOpU64SkipOffsetAndRollback\n";
  return true;
}

bool testPacketTypesAndSerializeTo() {
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::Discovery)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::ChatMessage)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::ChatHello)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::ChatHelloAck)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::ChatBye)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::FileMeta)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::FileChunk)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::FileAck)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::FileEnd)));
  CHECK(Packet::isValidPacketType(static_cast<std::uint8_t>(PacketType::FileCancel)));
  CHECK(!Packet::isValidPacketType(0xFE));

  DiscoveryPacket pkt;
  pkt.name = "Long";
  pkt.tcpPort = 5000;
  pkt.status = PeerStatus::Away;
  pkt.peerId = 0x11223344u;

  std::vector<std::uint8_t> wire;
  CHECK(pkt.serializeTo(wire));
  CHECK(wire.size() >= PACKET_HEADER_SIZE + DISCOVERY_PAYLOAD_MIN_SIZE);
  CHECK(wire.size() <= DISCOVERY_PACKET_MAX_SIZE);

  ByteRead in(wire);
  PacketHeader hdr;
  CHECK(Packet::decodeHeader(in, hdr));
  CHECK(hdr.type == PacketType::Discovery);
  CHECK(in.remaining() == hdr.payloadLength);

  DiscoveryPacket decoded;
  CHECK(decoded.decodePayload(in));
  CHECK(in.remaining() == 0);
  CHECK(decoded.name == "Long");
  CHECK(decoded.tcpPort == 5000);
  CHECK(decoded.status == PeerStatus::Away);
  CHECK(decoded.peerId == 0x11223344u);

  // Oversize payload must fail serializeTo() cleanly
  struct HugePacket : Packet {
    PacketType getType() const noexcept override { return PacketType::ChatMessage; }
    void encodePayload(ByteWrite &out) const override {
      std::vector<std::uint8_t> zeros(MAX_PACKET_PAYLOAD_SIZE + 1, 0);
      out.writeBytes(zeros.data(), zeros.size());
    }
    bool decodePayload(ByteRead &) override { return false; }
  } huge;
  std::vector<std::uint8_t> badWire = {1, 2, 3};
  CHECK(!huge.serializeTo(badWire));
  CHECK(badWire.empty());

  std::cout << "[PASS] testPacketTypesAndSerializeTo\n";
  return true;
}

bool testTcpSocketOptionsAndFragmentedPacketIO() {
  TcpSocket listener;
  CHECK(listener.createListener(0, 4));
  const std::uint16_t port = getBoundPort(listener);
  CHECK(port != 0);

  // Test connection refused on unused port with timeout overload
  {
    TcpSocket unusedListener;
    CHECK(unusedListener.createListener(0, 1));
    const std::uint16_t closedPort = getBoundPort(unusedListener);
    unusedListener.closeSocket();

    TcpSocket client;
    CHECK(!client.connectTo(SockAddr::loopback(closedPort), 500));
  }

  std::atomic<bool> running{true};
  std::thread serverThread([&]() {
    SockAddr peerAddr;
    TcpSocket accepted = listener.acceptClient(peerAddr);
    if (!accepted.isValid())
      return;

    DiscoveryPacket pkt;
    pkt.name = "FragmentedPeer";
    pkt.tcpPort = 5555;
    pkt.status = PeerStatus::Online;
    pkt.peerId = 0x55667788u;
    std::vector<std::uint8_t> wire;
    if (!pkt.serializeTo(wire))
      return;

    // Send 2 bytes at a time to simulate TCP segmentation
    for (std::size_t pos = 0; pos < wire.size();) {
      const std::size_t n = (wire.size() - pos < 2) ? (wire.size() - pos) : 2;
      if (!accepted.sendAll(wire.data() + pos, n))
        break;
      pos += n;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    accepted.closeSocket();
  });

  TcpSocket client;
  CHECK(client.connectTo(SockAddr::loopback(port), 1500));
  CHECK(client.setNoDelay(true));
  CHECK(client.setSendTimeoutMs(2000));

  PacketHeader hdr;
  std::vector<std::uint8_t> payload;
  CHECK(recvPacket(client, hdr, payload, running, 2500) == RecvPacketStatus::Ok);
  CHECK(hdr.type == PacketType::Discovery);

  ByteRead pin(payload);
  DiscoveryPacket got;
  CHECK(got.decodePayload(pin));
  CHECK(got.name == "FragmentedPeer");
  CHECK(got.peerId == 0x55667788u);

  // Peer closed cleanly -> Closed
  CHECK(recvPacket(client, hdr, payload, running, 1000) ==
        RecvPacketStatus::Closed);

  serverThread.join();
  listener.closeSocket();

  std::cout << "[PASS] testTcpSocketOptionsAndFragmentedPacketIO\n";
  return true;
}

bool testZeroTimeoutWaitAndStalledPartialHeaderTimeout() {
  TcpSocket listener;
  CHECK(listener.createListener(0, 4));
  SockAddr bound;
  SockLen len = bound.getStorageSize();
  CHECK(::getsockname(listener.nativeSocket(), bound.getPointerAddr(), &len) !=
        SOCK_ERROR);
  const std::uint16_t port = bound.getPort();

  std::atomic<bool> done{false};
  std::thread serverThread([&]() {
    SockAddr peer;
    TcpSocket accepted = listener.acceptClient(peer);
    if (!accepted.isValid())
      return;
    const std::uint8_t partial[3] = {'S', 'C', 0x01};
    accepted.sendAll(partial, sizeof(partial));
    while (!done.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    accepted.closeSocket();
  });

  TcpSocket client;
  CHECK(client.connectTo(SockAddr::loopback(port), 1500));
  // Wait until data arrives, then verify waitReadable(0) returns 1 on POSIX too.
  CHECK(client.waitReadable(1500) == 1);
  CHECK(client.waitReadable(0) == 1);

  std::atomic<bool> running{true};
  PacketHeader hdr;
  std::vector<std::uint8_t> payload;
  const auto t0 = std::chrono::steady_clock::now();
  CHECK(recvPacket(client, hdr, payload, running, 250) ==
        RecvPacketStatus::Timeout);
  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  CHECK(elapsedMs >= 180 && elapsedMs < 2000);

  done.store(true);
  client.closeSocket();
  serverThread.join();
  listener.closeSocket();

  std::cout << "[PASS] testZeroTimeoutWaitAndStalledPartialHeaderTimeout\n";
  return true;
}

} // namespace

int main() {
  NetGuard netGuard;
  if (!netGuard.ok) {
    std::cerr << "[FAIL] netInit() failed\n";
    return 1;
  }

  if (!testByteOpU64SkipOffsetAndRollback())
    return 1;
  if (!testPacketTypesAndSerializeTo())
    return 1;
  if (!testTcpSocketOptionsAndFragmentedPacketIO())
    return 1;
  if (!testZeroTimeoutWaitAndStalledPartialHeaderTimeout())
    return 1;

  std::cout << "All ByteOP/Packet/TcpPacketIO tests passed!\n";
  return 0;
}
