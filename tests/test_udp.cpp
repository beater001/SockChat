#include "net/SockAddr.hpp"
#include "net/UdpSocket.hpp"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {

struct NetGuard {
  NetGuard() {
    if (!netInit()) {
      std::cerr << "netInit failed\n";
      std::exit(1);
    }
  }
  ~NetGuard() { netCleanup(); }
};

void check(bool cond, const char *msg) {
  if (!cond) {
    std::cerr << "[FAIL] " << msg << '\n';
    std::exit(1);
  }
}

std::uint16_t bindUdpListenerOnAvailablePort(UdpSocket &listener,
                                             std::uint16_t startPort,
                                             std::uint16_t endPort) {
  for (std::uint16_t port = startPort; port <= endPort; ++port) {
    if (listener.createListener(port))
      return port;
  }
  return 0;
}

void testUdpLoopbackAndReuse() {
  UdpSocket receiver1;
  std::uint16_t port = bindUdpListenerOnAvailablePort(receiver1, 19090, 19190);
  check(port != 0, "Failed to bind first UDP listener");

  UdpSocket receiver2;
  check(receiver2.createListener(port),
        "Second UDP listener on same port must succeed via setReuseAddr");

  UdpSocket sender;
  check(sender.openSocket(), "UdpSocket::openSocket() default call must work");
  check(sender.setBroadcast(true), "setBroadcast(true) must succeed");

  const char msg[] = "Hello SockChat UDP!";
  NetResult sent = sender.sendTo(SockAddr::loopback(port), msg, sizeof(msg));
  check(sent == static_cast<NetResult>(sizeof(msg)),
        "UDP sendTo loopback byte count mismatch");
  check(sender.lastError() == 0, "Successful sendTo must set lastError() == 0");

  check(receiver1.setRecvTimeoutMs(150), "receiver1 setRecvTimeoutMs failed");
  check(receiver2.setRecvTimeoutMs(150), "receiver2 setRecvTimeoutMs failed");

  char buf[64]{};
  SockAddr fromAddr;
  NetResult r1 = receiver1.recvFrom(fromAddr, buf, sizeof(buf));
  if (r1 == SOCK_ERROR && netIsTimedOut(receiver1.lastError())) {
    // Under SO_REUSEPORT on Linux, unicast loopback may land on receiver2.
    r1 = receiver2.recvFrom(fromAddr, buf, sizeof(buf));
  }
  check(r1 == static_cast<NetResult>(sizeof(msg)),
        "UDP recvFrom loopback byte count mismatch");
  check(std::memcmp(buf, msg, sizeof(msg)) == 0,
        "UDP received payload mismatch");
  check(fromAddr.isValid(), "UDP sender SockAddr must be valid");
  check(fromAddr.getIp() == "127.0.0.1", "UDP sender IP must be 127.0.0.1");
  check(fromAddr.getPort() > 0, "UDP sender port must be > 0");
}

void testUdpTimeout() {
  UdpSocket listener;
  std::uint16_t port = bindUdpListenerOnAvailablePort(listener, 19200, 19300);
  check(port != 0, "Failed to bind UDP timeout listener");
  check(listener.setRecvTimeoutMs(80), "setRecvTimeoutMs(80) failed");

  char buf[32]{};
  SockAddr fromAddr;
  NetResult n = listener.recvFrom(fromAddr, buf, sizeof(buf));
  check(n == SOCK_ERROR, "recvFrom on timeout must return SOCK_ERROR");
  check(!fromAddr.isValid(), "Timed-out recvFrom must reset sender SockAddr");
  check(netIsTimedOut(listener.lastError()),
        "Expected netIsTimedOut(lastError()) == true on UDP timeout");
}

void testUdpNonBlockingAndErrors() {
  UdpSocket closedSock;
  SockAddr fromAddr;
  char buf[16]{};
  check(closedSock.recvFrom(fromAddr, buf, sizeof(buf)) == SOCK_ERROR,
        "recvFrom on closed socket must fail");
  check(closedSock.lastError() == NET_ERR_BADF,
        "recvFrom on closed socket must set NET_ERR_BADF");

  UdpSocket sender;
  check(sender.openSocket(), "openSocket failed");
  check(sender.sendTo(SockAddr(), buf, 1) == SOCK_ERROR,
        "sendTo invalid SockAddr must fail");
  check(sender.lastError() == NET_ERR_INVAL,
        "sendTo invalid SockAddr must set NET_ERR_INVAL");

  UdpSocket nbListener;
  std::uint16_t port = bindUdpListenerOnAvailablePort(nbListener, 19310, 19410);
  check(port != 0, "Failed to bind non-blocking UDP listener");
  check(nbListener.setNonBlocking(true), "UDP setNonBlocking(true) failed");
  check(nbListener.recvFrom(fromAddr, buf, sizeof(buf)) == SOCK_ERROR,
        "Non-blocking recvFrom with no packet must return SOCK_ERROR");
  check(!fromAddr.isValid(), "Failed non-blocking recvFrom must reset addr");
  check(netIsWouldBlock(nbListener.lastError()),
        "Expected netIsWouldBlock(lastError()) == true on non-blocking UDP");
}

} // namespace

int main() {
  NetGuard guard;
  testUdpLoopbackAndReuse();
  testUdpTimeout();
  testUdpNonBlockingAndErrors();
  std::cout << "[PASS] test_udp\n";
  return 0;
}
