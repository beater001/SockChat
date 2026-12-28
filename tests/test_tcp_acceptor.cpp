#include "net/SockAddr.hpp"
#include "net/TcpSocket.hpp"
#include "platform/NetGuard.hpp"
#include "protocol/TcpAcceptor.hpp"
#include "protocol/TcpPacketIO.hpp"
#include "protocol/chat/ChatPacket.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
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

TcpSocket makeLoopbackListener(std::uint16_t &outPort) {
  TcpSocket listener;
  if (!listener.createListener(0, 8)) {
    outPort = 0;
    return listener;
  }
  SockAddr bound;
  SockLen len = bound.getStorageSize();
  if (::getsockname(listener.nativeSocket(), bound.getPointerAddr(), &len) ==
      SOCK_ERROR) {
    listener.closeSocket();
    outPort = 0;
    return listener;
  }
  outPort = bound.getPort();
  return listener;
}

bool testInvalidAndDoubleStart() {
  TcpAcceptor acceptor;
  CHECK(!acceptor.isRunning());
  CHECK(!acceptor.start(TcpSocket{}, TcpDispatchCallbacks{}));
  CHECK(!acceptor.isRunning());

  std::uint16_t port1 = 0;
  TcpSocket l1 = makeLoopbackListener(port1);
  CHECK(l1.isValid() && port1 != 0);
  CHECK(acceptor.start(std::move(l1), TcpDispatchCallbacks{}));
  CHECK(acceptor.isRunning());

  std::uint16_t port2 = 0;
  TcpSocket l2 = makeLoopbackListener(port2);
  CHECK(l2.isValid() && port2 != 0);
  CHECK(!acceptor.start(std::move(l2), TcpDispatchCallbacks{}));

  acceptor.stop();
  CHECK(!acceptor.isRunning());
  acceptor.stop(); // idempotent
  std::cout << "[PASS] testInvalidAndDoubleStart\n";
  return true;
}

bool testSlowlorisPartialHeaderCancelledByStop() {
  std::uint16_t port = 0;
  TcpSocket listener = makeLoopbackListener(port);
  CHECK(listener.isValid() && port != 0);

  TcpAcceptor acceptor;
  CHECK(acceptor.start(std::move(listener), TcpDispatchCallbacks{}));

  TcpSocket slowClient;
  CHECK(slowClient.connectTo(SockAddr::loopback(port, AF_INET), 2000));
  const std::uint8_t partial[3] = {'S', 'C', 0x01};
  CHECK(slowClient.sendAll(partial, sizeof(partial)));

  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  CHECK(acceptor.activeConnectionCount() == 1);

  const auto t0 = std::chrono::steady_clock::now();
  acceptor.stop();
  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
  CHECK(elapsedMs < 1500);
  CHECK(!acceptor.isRunning());
  std::cout << "[PASS] testSlowlorisPartialHeaderCancelledByStop\n";
  return true;
}

bool testCallbackExceptionDoesNotCrash() {
  std::uint16_t port = 0;
  TcpSocket listener = makeLoopbackListener(port);
  CHECK(listener.isValid() && port != 0);

  std::atomic<int> called{0};
  TcpDispatchCallbacks cbs;
  cbs.onChatConnection = [&](std::shared_ptr<TcpSocket> /*sock*/,
                             const std::string & /*ip*/,
                             const ChatHelloPacket & /*hello*/) {
    called.fetch_add(1);
    throw std::runtime_error("boom");
  };

  TcpAcceptor acceptor;
  CHECK(acceptor.start(std::move(listener), std::move(cbs)));

  TcpSocket client;
  CHECK(client.connectTo(SockAddr::loopback(port, AF_INET), 2000));
  ChatHelloPacket hello;
  hello.peerId = 42;
  hello.tcpPort = 5000;
  hello.name = "Tester";
  CHECK(sendPacket(client, hello));

  for (int i = 0; i < 40 && called.load() == 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  }
  CHECK(called.load() == 1);

  std::uint8_t byte = 0;
  int err = 0;
  CHECK(client.waitReadable(1000) == 1);
  CHECK(client.recvSome(&byte, 1, err) <= 0);

  acceptor.stop();
  std::cout << "[PASS] testCallbackExceptionDoesNotCrash\n";
  return true;
}

bool testMalformedHeaderClosed() {
  std::uint16_t port = 0;
  TcpSocket listener = makeLoopbackListener(port);
  CHECK(listener.isValid() && port != 0);

  std::atomic<int> called{0};
  TcpDispatchCallbacks cbs;
  cbs.onChatConnection = [&](std::shared_ptr<TcpSocket>, const std::string &,
                             const ChatHelloPacket &) { called.fetch_add(1); };
  cbs.onFileConnection = [&](std::shared_ptr<TcpSocket>, const std::string &,
                             const FileMetaPacket &) { called.fetch_add(1); };

  TcpAcceptor acceptor;
  CHECK(acceptor.start(std::move(listener), std::move(cbs)));

  TcpSocket client;
  CHECK(client.connectTo(SockAddr::loopback(port, AF_INET), 2000));
  const std::uint8_t junk[8] = {'X', 'X', 0xFF, 0x99, 0, 0, 0, 0};
  CHECK(client.sendAll(junk, sizeof(junk)));

  std::uint8_t byte = 0;
  int err = 0;
  CHECK(client.waitReadable(1000) == 1);
  CHECK(client.recvSome(&byte, 1, err) <= 0);
  CHECK(called.load() == 0);

  acceptor.stop();
  std::cout << "[PASS] testMalformedHeaderClosed\n";
  return true;
}

} // namespace

int main() {
  NetGuard guard;
  if (!guard.ok) {
    std::cerr << "[FAIL] netInit() failed\n";
    return 1;
  }

  if (!testInvalidAndDoubleStart())
    return 1;
  if (!testSlowlorisPartialHeaderCancelledByStop())
    return 1;
  if (!testCallbackExceptionDoesNotCrash())
    return 1;
  if (!testMalformedHeaderClosed())
    return 1;

  std::cout << "All TcpAcceptor tests passed!\n";
  return 0;
}
