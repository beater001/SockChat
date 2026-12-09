#include "net/SockAddr.hpp"
#include "net/UdpSocket.hpp"
#include "platform/NetGuard.hpp"
#include "platform/NetPlatform.hpp"
#include "protocol/ByteOP.hpp"
#include "protocol/Packet.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include "protocol/discovery/DiscoveryService.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <stdexcept>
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

std::uint16_t pickFreeUdpPort() {
  UdpSocket sock;
  if (!sock.openSocket(AF_INET))
    return 0;
  SockAddr any = SockAddr::any(0, AF_INET);
  if (::bind(sock.nativeSocket(), any.getPointerAddr(), any.getAddrSize()) ==
      SOCK_ERROR) {
    return 0;
  }
  SockAddr bound;
  SockLen len = bound.getStorageSize();
  if (::getsockname(sock.nativeSocket(), bound.getPointerAddr(), &len) ==
      SOCK_ERROR) {
    return 0;
  }
  return bound.getPort();
}

bool sendRawUdp(std::uint16_t port, const void *data, std::size_t len) {
  UdpSocket sender;
  if (!sender.openSocket(AF_INET))
    return false;
  const SockAddr target = SockAddr::loopback(port, AF_INET);
  return sender.sendTo(target, data, len) != SOCK_ERROR;
}

bool sendPacketLoopback(std::uint16_t port, const Packet &pkt) {
  const std::vector<std::uint8_t> bytes = pkt.serialize();
  if (bytes.empty())
    return false;
  return sendRawUdp(port, bytes.data(), bytes.size());
}

template <typename Pred>
bool waitUntil(std::mutex &mtx, std::condition_variable &cv, int timeoutMs,
               Pred pred) {
  std::unique_lock<std::mutex> lock(mtx);
  return cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), pred);
}

bool testLifecycleAndConfigGuards() {
  const std::uint16_t port = pickFreeUdpPort();
  CHECK(port != 0);

  DiscoveryConfig badCfg;
  badCfg.localName = "";
  badCfg.udpPort = port;
  badCfg.broadcastIp = "not-an-ip";
  badCfg.announceIntervalSec = 0;
  badCfg.peerTimeoutSec = 0;

  DiscoveryService badSvc(badCfg);
  CHECK(!badSvc.isRunning());
  CHECK(badSvc.localPeerId() != 0);
  CHECK(badSvc.localStatus() == PeerStatus::Online);
  badSvc.setStatus(PeerStatus::Offline);
  CHECK(badSvc.localStatus() == PeerStatus::Online);
  badSvc.stop();
  CHECK(!badSvc.start());
  CHECK(!badSvc.isRunning());

  DiscoveryConfig goodCfg;
  goodCfg.localName = "Tester";
  goodCfg.localTcpPort = 5000;
  goodCfg.udpPort = port;
  goodCfg.broadcastIp = "127.0.0.1";

  DiscoveryService svc(goodCfg);
  CHECK(svc.start());
  CHECK(svc.isRunning());
  CHECK(svc.start()); // idempotent start
  svc.stop();
  CHECK(!svc.isRunning());
  svc.stop(); // idempotent stop

  std::cout << "[PASS] testLifecycleAndConfigGuards\n";
  return true;
}

bool testTwoPeersDiscoveryStatusAndGracefulOffline() {
  const std::uint16_t port = pickFreeUdpPort();
  CHECK(port != 0);

  DiscoveryConfig cfgA;
  cfgA.localName = "Quan";
  cfgA.localTcpPort = 5001;
  cfgA.udpPort = port;
  cfgA.broadcastIp = "127.255.255.255";
  cfgA.announceIntervalSec = 1;
  cfgA.peerTimeoutSec = 3;

  DiscoveryConfig cfgB;
  cfgB.localName = "Minh";
  cfgB.localTcpPort = 5002;
  cfgB.udpPort = port;
  cfgB.broadcastIp = "127.255.255.255";
  cfgB.announceIntervalSec = 1;
  cfgB.peerTimeoutSec = 3;

  DiscoveryService svcA(cfgA);
  DiscoveryService svcB(cfgB);

  std::mutex mtx;
  std::condition_variable cv;
  bool aSawBOnline = false;
  bool bSawAOnline = false;
  bool aSawBAway = false;
  bool aSawBOffline = false;
  PeerInfo capturedB;

  svcA.setCallbacks({
      [&](const PeerInfo &p) {
        std::lock_guard<std::mutex> lock(mtx);
        if (p.peerId == svcB.localPeerId()) {
          aSawBOnline = true;
          capturedB = p;
          cv.notify_all();
        }
      },
      [&](const PeerInfo &p) {
        std::lock_guard<std::mutex> lock(mtx);
        if (p.peerId == svcB.localPeerId() && p.status == PeerStatus::Offline) {
          aSawBOffline = true;
          cv.notify_all();
        }
      },
      [&](const PeerInfo &p) {
        std::lock_guard<std::mutex> lock(mtx);
        if (p.peerId == svcB.localPeerId() && p.status == PeerStatus::Away) {
          aSawBAway = true;
          cv.notify_all();
        }
      },
      nullptr,
  });

  svcB.setCallbacks({
      [&](const PeerInfo &p) {
        std::lock_guard<std::mutex> lock(mtx);
        if (p.peerId == svcA.localPeerId()) {
          bSawAOnline = true;
          cv.notify_all();
        }
      },
      nullptr,
      nullptr,
      nullptr,
  });

  CHECK(svcA.start());
  CHECK(svcB.start());

  CHECK(waitUntil(mtx, cv, 3500, [&] { return aSawBOnline && bSawAOnline; }));
  CHECK(capturedB.name == "Minh");
  CHECK(capturedB.tcpPort == 5002);
  CHECK(capturedB.status == PeerStatus::Online);

  const auto peersA = svcA.getOnlinePeers();
  CHECK(peersA.size() == 1);
  CHECK(peersA[0].peerId == svcB.localPeerId());

  const auto peersB = svcB.getOnlinePeers();
  CHECK(peersB.size() == 1);
  CHECK(peersB[0].peerId == svcA.localPeerId());

  svcB.setStatus(PeerStatus::Away);
  CHECK(svcB.localStatus() == PeerStatus::Away);
  CHECK(waitUntil(mtx, cv, 2500, [&] { return aSawBAway; }));

  const auto peersAfterAway = svcA.getOnlinePeers();
  CHECK(peersAfterAway.size() == 1);
  CHECK(peersAfterAway[0].status == PeerStatus::Away);

  // Graceful stop sends Offline immediately (must clear well before 3s timeout)
  svcB.stop();
  CHECK(waitUntil(mtx, cv, 1500, [&] { return aSawBOffline; }));
  CHECK(svcA.getOnlinePeers().empty());

  svcA.stop();
  std::cout << "[PASS] testTwoPeersDiscoveryStatusAndGracefulOffline\n";
  return true;
}

bool testTimeoutCleanupAndNameSanitize() {
  const std::uint16_t port = pickFreeUdpPort();
  CHECK(port != 0);

  DiscoveryConfig cfg;
  cfg.localName = "Watcher";
  cfg.localTcpPort = 5010;
  cfg.udpPort = port;
  cfg.broadcastIp = "127.0.0.1";
  cfg.announceIntervalSec = 1;
  cfg.peerTimeoutSec = 2;

  DiscoveryService svc(cfg);
  std::mutex mtx;
  std::condition_variable cv;
  bool sawOnline = false;
  bool sawOffline = false;
  PeerInfo onlineInfo;
  PeerInfo offlineInfo;

  svc.setCallbacks({
      [&](const PeerInfo &p) {
        std::lock_guard<std::mutex> lock(mtx);
        sawOnline = true;
        onlineInfo = p;
        cv.notify_all();
      },
      [&](const PeerInfo &p) {
        std::lock_guard<std::mutex> lock(mtx);
        sawOffline = true;
        offlineInfo = p;
        cv.notify_all();
      },
      nullptr,
      nullptr,
  });

  CHECK(svc.start());

  DiscoveryPacket fakePeer;
  fakePeer.name = "Huy\r\n\x07\x7F";
  fakePeer.tcpPort = 6001;
  fakePeer.status = PeerStatus::Online;
  fakePeer.peerId = 0x11223344u;
  CHECK(sendPacketLoopback(port, fakePeer));

  CHECK(waitUntil(mtx, cv, 2000, [&] { return sawOnline; }));
  CHECK(onlineInfo.name == "Huy");
  CHECK(onlineInfo.tcpPort == 6001);
  CHECK(svc.getOnlinePeers().size() == 1);

  // No further packets -> must expire after ~2s timeout
  CHECK(waitUntil(mtx, cv, 4500, [&] { return sawOffline; }));
  CHECK(offlineInfo.peerId == 0x11223344u);
  CHECK(offlineInfo.status == PeerStatus::Offline);
  CHECK(svc.getOnlinePeers().empty());

  svc.stop();
  std::cout << "[PASS] testTimeoutCleanupAndNameSanitize\n";
  return true;
}

bool testMalformedPacketsAndFiltering() {
  // Direct Packet::isValidPacketType & decodeHeader check
  CHECK(Packet::isValidPacketType(0x01));
  CHECK(Packet::isValidPacketType(0x10));
  CHECK(Packet::isValidPacketType(0x20));
  CHECK(Packet::isValidPacketType(0x21));
  CHECK(Packet::isValidPacketType(0x22));
  CHECK(!Packet::isValidPacketType(0x00));
  CHECK(!Packet::isValidPacketType(0x02));
  CHECK(!Packet::isValidPacketType(0x99));

  {
    ByteWrite raw;
    raw.writeU8(PROTOCOL_MAGIC_0);
    raw.writeU8(PROTOCOL_MAGIC_1);
    raw.writeU8(PROTOCOL_VERSION);
    raw.writeU8(0x99); // invalid PacketType
    raw.writeU32(0);
    ByteRead in(raw.buffer());
    PacketHeader hdr;
    CHECK(!Packet::decodeHeader(in, hdr));
  }

  const std::uint16_t port = pickFreeUdpPort();
  CHECK(port != 0);

  DiscoveryConfig cfg;
  cfg.localName = "Guard";
  cfg.localTcpPort = 5020;
  cfg.udpPort = port;
  cfg.broadcastIp = "127.0.0.1";

  DiscoveryService svc(cfg);
  std::atomic<int> callbackEvents{0};
  svc.setCallbacks({
      [&](const PeerInfo &) { callbackEvents.fetch_add(1); },
      [&](const PeerInfo &) { callbackEvents.fetch_add(1); },
      [&](const PeerInfo &) { callbackEvents.fetch_add(1); },
      nullptr,
  });
  CHECK(svc.start());

  // 1. Empty & truncated packets
  CHECK(sendRawUdp(port, nullptr, 0));
  const std::uint8_t shortHdr[4] = {'S', 'C', 0x01, 0x01};
  CHECK(sendRawUdp(port, shortHdr, sizeof(shortHdr)));

  // 2. Wrong magic & wrong version
  const std::uint8_t badMagic[8] = {'X', 'C', 0x01, 0x01, 0, 0, 0, 0};
  const std::uint8_t badVer[8] = {'S', 'C', 0x02, 0x01, 0, 0, 0, 0};
  CHECK(sendRawUdp(port, badMagic, sizeof(badMagic)));
  CHECK(sendRawUdp(port, badVer, sizeof(badVer)));

  // 3. Invalid PacketType & non-Discovery PacketType
  const std::uint8_t badType[8] = {'S', 'C', 0x01, 0x99, 0, 0, 0, 0};
  const std::uint8_t chatType[8] = {'S', 'C', 0x01, 0x10, 0, 0, 0, 0};
  CHECK(sendRawUdp(port, badType, sizeof(badType)));
  CHECK(sendRawUdp(port, chatType, sizeof(chatType)));

  // 4. Valid Discovery with trailing garbage byte
  {
    DiscoveryPacket valid;
    valid.name = "BadPad";
    valid.tcpPort = 6002;
    valid.status = PeerStatus::Online;
    valid.peerId = 0x22334455u;
    std::vector<std::uint8_t> withTrailer = valid.serialize();
    withTrailer.push_back(0xAA);
    CHECK(sendRawUdp(port, withTrailer.data(), withTrailer.size()));
  }

  // 5. Valid Discovery header with invalid PeerStatus (0x55)
  {
    ByteWrite payload;
    payload.writeString("BadStatus");
    payload.writeU16(6003);
    payload.writeU8(0x55);
    payload.writeU32(0x33445566u);
    ByteWrite pkt;
    Packet::encodeHeader(pkt, PacketType::Discovery,
                         static_cast<std::uint32_t>(payload.size()));
    pkt.writeBytes(payload.data(), payload.size());
    CHECK(sendRawUdp(port, pkt.data(), pkt.size()));
  }

  // 6. peerId == 0 & self peerId
  {
    DiscoveryPacket zeroId;
    zeroId.name = "Zero";
    zeroId.tcpPort = 6004;
    zeroId.status = PeerStatus::Online;
    zeroId.peerId = 0;
    CHECK(sendPacketLoopback(port, zeroId));

    DiscoveryPacket selfPkt;
    selfPkt.name = "Self";
    selfPkt.tcpPort = 5020;
    selfPkt.status = PeerStatus::Online;
    selfPkt.peerId = svc.localPeerId();
    CHECK(sendPacketLoopback(port, selfPkt));
  }

  // 7. Offline for unknown peer must not emit callback
  {
    DiscoveryPacket unknownBye;
    unknownBye.name = "Ghost";
    unknownBye.tcpPort = 6005;
    unknownBye.status = PeerStatus::Offline;
    unknownBye.peerId = 0xABCDEF01u;
    CHECK(sendPacketLoopback(port, unknownBye));
  }

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  CHECK(callbackEvents.load() == 0);
  CHECK(svc.getOnlinePeers().empty());

  svc.stop();
  std::cout << "[PASS] testMalformedPacketsAndFiltering\n";
  return true;
}

bool testCallbackNoDeadlockAndDeterministicOrder() {
  const std::uint16_t port = pickFreeUdpPort();
  CHECK(port != 0);

  DiscoveryConfig cfg;
  cfg.localName = "Host";
  cfg.localTcpPort = 5030;
  cfg.udpPort = port;
  cfg.broadcastIp = "127.0.0.1";
  cfg.announceIntervalSec = 10;
  cfg.peerTimeoutSec = 10;

  DiscoveryService svc(cfg);
  std::mutex mtx;
  std::condition_variable cv;
  int onlineCount = 0;
  std::size_t snapshotInCallback = 0;

  // Callback invokes getOnlinePeers() and setStatus() to verify zero deadlock
  svc.setCallbacks({
      [&](const PeerInfo &) {
        const auto current = svc.getOnlinePeers();
        svc.setStatus(PeerStatus::Away);
        std::lock_guard<std::mutex> lock(mtx);
        snapshotInCallback = current.size();
        ++onlineCount;
        cv.notify_all();
      },
      nullptr,
      nullptr,
      nullptr,
  });
  CHECK(svc.start());

  const std::pair<const char *, std::uint32_t> peers[3] = {
      {"Zed", 0x100u},
      {"An", 0x300u},
      {"Binh", 0x200u},
  };
  for (const auto &entry : peers) {
    DiscoveryPacket pkt;
    pkt.name = entry.first;
    pkt.tcpPort = 6100;
    pkt.status = PeerStatus::Online;
    pkt.peerId = entry.second;
    CHECK(sendPacketLoopback(port, pkt));
  }

  CHECK(waitUntil(mtx, cv, 2500, [&] { return onlineCount == 3; }));
  CHECK(snapshotInCallback == 3);
  CHECK(svc.localStatus() == PeerStatus::Away);

  const auto ordered = svc.getOnlinePeers();
  CHECK(ordered.size() == 3);
  CHECK(ordered[0].name == "An");
  CHECK(ordered[1].name == "Binh");
  CHECK(ordered[2].name == "Zed");

  svc.stop();
  std::cout << "[PASS] testCallbackNoDeadlockAndDeterministicOrder\n";
  return true;
}

bool testConcurrentStopRestartAndCallbackExceptionSafety() {
  const std::uint16_t port = pickFreeUdpPort();
  CHECK(port != 0);

  DiscoveryConfig cfg;
  cfg.localName = "Resilient";
  cfg.localTcpPort = 5040;
  cfg.udpPort = port;
  cfg.broadcastIp = "127.0.0.1";
  cfg.announceIntervalSec = 10;
  cfg.peerTimeoutSec = 10;

  DiscoveryService svc(cfg);
  std::mutex mtx;
  std::condition_variable cv;
  bool sawSecondPeer = false;

  svc.setCallbacks({
      [&](const PeerInfo &p) {
        if (p.peerId == 0xAABB0001u)
          throw std::runtime_error("simulated callback failure");
        std::lock_guard<std::mutex> lock(mtx);
        if (p.peerId == 0xAABB0002u) {
          sawSecondPeer = true;
          cv.notify_all();
        }
      },
      nullptr,
      nullptr,
      nullptr,
  });

  for (int iter = 0; iter < 3; ++iter) {
    CHECK(svc.start());
    CHECK(svc.isRunning());

    DiscoveryPacket p1;
    p1.name = "Thrower";
    p1.tcpPort = 6201;
    p1.status = PeerStatus::Online;
    p1.peerId = 0xAABB0001u;
    CHECK(sendPacketLoopback(port, p1));

    DiscoveryPacket p2;
    p2.name = "Survivor";
    p2.tcpPort = 6202;
    p2.status = PeerStatus::Online;
    p2.peerId = 0xAABB0002u;
    CHECK(sendPacketLoopback(port, p2));

    CHECK(waitUntil(mtx, cv, 2500, [&] { return sawSecondPeer; }));

    // Concurrent stop() from two threads must not crash or double-join
    std::thread t1([&] { svc.stop(); });
    std::thread t2([&] { svc.stop(); });
    t1.join();
    t2.join();

    CHECK(!svc.isRunning());
    CHECK(svc.getOnlinePeers().empty()); // peer table cleared on stop()
    sawSecondPeer = false;
  }

  std::cout << "[PASS] testConcurrentStopRestartAndCallbackExceptionSafety\n";
  return true;
}

} // namespace

int main() {
  NetGuard netGuard;
  if (!netGuard.ok) {
    std::cerr << "[FAIL] netInit() failed\n";
    return 1;
  }

  if (!testLifecycleAndConfigGuards())
    return 1;
  if (!testTwoPeersDiscoveryStatusAndGracefulOffline())
    return 1;
  if (!testTimeoutCleanupAndNameSanitize())
    return 1;
  if (!testMalformedPacketsAndFiltering())
    return 1;
  if (!testCallbackNoDeadlockAndDeterministicOrder())
    return 1;
  if (!testConcurrentStopRestartAndCallbackExceptionSafety())
    return 1;

  std::cout << "All DiscoveryService tests passed!\n";
  return 0;
}
