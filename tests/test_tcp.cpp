#include "net/SockAddr.hpp"
#include "net/TcpSocket.hpp"
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <utility>
#include <vector>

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

std::uint16_t bindTcpListenerOnAvailablePort(TcpSocket &listener,
                                             std::uint16_t startPort,
                                             std::uint16_t endPort) {
  for (std::uint16_t port = startPort; port <= endPort; ++port) {
    if (listener.createListener(port, 8))
      return port;
  }
  return 0;
}

void testSockAddr() {
  SockAddr empty;
  check(!empty.isValid(), "Default SockAddr must be invalid");
  check(empty.getAddrSize() == 0, "Invalid SockAddr size must be 0");
  check(empty.getIp().empty(), "Invalid SockAddr IP must be empty");
  check(empty.getPort() == 0, "Invalid SockAddr port must be 0");

  SockAddr bad("999.999.1.1", 8080);
  check(!bad.isValid(), "Malformed IPv4 must be invalid");

  SockAddr v4 = SockAddr::loopback(8080);
  check(v4.isValid(), "IPv4 loopback must be valid");
  check(v4.getFamily() == AF_INET, "IPv4 family mismatch");
  check(v4.getIp() == "127.0.0.1", "IPv4 loopback string mismatch");
  check(v4.getPort() == 8080, "IPv4 port mismatch");

  SockAddr bcast = SockAddr::broadcast(9000);
  check(bcast.isValid(), "Broadcast addr must be valid");
  check(bcast.getIp() == "255.255.255.255", "Broadcast IP mismatch");
  check(bcast.getPort() == 9000, "Broadcast port mismatch");

  SockAddr v6 = SockAddr::loopback(8443, AF_INET6);
  check(v6.isValid(), "IPv6 loopback must be valid");
  check(v6.getFamily() == AF_INET6, "IPv6 family mismatch");
  check(v6.getIp() == "::1", "IPv6 loopback string mismatch");
  check(v6.getPort() == 8443, "IPv6 port mismatch");

  SockAddr autoV6("::1", 9443, AF_UNSPEC);
  check(autoV6.isValid() && autoV6.getFamily() == AF_INET6,
        "AF_UNSPEC should parse IPv6");
}

void testTcpLoopbackTransferAndEof() {
  TcpSocket probe;
  check(probe.openSocket(), "TcpSocket::openSocket() default call must work");
  check(probe.isValid(), "Opened TcpSocket must be valid");
  probe.closeSocket();
  check(!probe.isValid(), "Closed TcpSocket must be invalid");

  TcpSocket listener;
  std::uint16_t port = bindTcpListenerOnAvailablePort(listener, 18080, 18180);
  check(port != 0, "Failed to bind TCP listener on loopback port range");

  constexpr std::size_t kPayloadSize = 256 * 1024;
  std::vector<std::uint8_t> expected(kPayloadSize);
  for (std::size_t i = 0; i < kPayloadSize; ++i)
    expected[i] = static_cast<std::uint8_t>((i * 31 + 7) & 0xFF);

  std::thread clientThread([port, &expected]() {
    TcpSocket client;
    check(client.connectTo(SockAddr::loopback(port)),
          "Client connectTo loopback failed");

    TcpSocket movedClient = std::move(client);
    check(!client.isValid(), "Moved-from TcpSocket must be invalid");
    check(movedClient.isValid(), "Moved-to TcpSocket must be valid");

    check(movedClient.sendAll(expected.data(), expected.size()),
          "Client sendAll 256KiB failed");
    movedClient.closeSocket();
  });

  SockAddr peerAddr;
  TcpSocket serverConn = listener.acceptClient(peerAddr);
  check(serverConn.isValid(), "acceptClient failed");
  check(peerAddr.isValid(), "Accepted peer SockAddr must be valid");
  check(peerAddr.getIp() == "127.0.0.1", "Accepted peer IP must be 127.0.0.1");
  check(peerAddr.getPort() > 0, "Accepted peer port must be > 0");

  std::vector<std::uint8_t> actual(kPayloadSize, 0);
  check(serverConn.recvAll(actual.data(), actual.size()),
        "Server recvAll 256KiB failed");
  check(actual == expected, "Received TCP payload does not match sent data");

  clientThread.join();

  std::uint8_t extra = 0;
  check(!serverConn.recvAll(&extra, 1),
        "recvAll after peer close must return false");
  check(serverConn.lastError() == 0,
        "Clean EOF must set lastError() == 0");
}

void testTcpRecvTimeout() {
  TcpSocket listener;
  std::uint16_t port = bindTcpListenerOnAvailablePort(listener, 18200, 18300);
  check(port != 0, "Failed to bind TCP timeout listener");

  TcpSocket client;
  check(client.connectTo(SockAddr::loopback(port)),
        "Timeout test client connectTo failed");

  SockAddr peerAddr;
  TcpSocket serverConn = listener.acceptClient(peerAddr);
  check(serverConn.isValid(), "Timeout test acceptClient failed");
  check(serverConn.setRecvTimeoutMs(80), "setRecvTimeoutMs(80) failed");

  std::uint8_t buf[16]{};
  check(!serverConn.recvAll(buf, sizeof(buf)),
        "recvAll on idle timed-out socket must return false");
  check(netIsTimedOut(serverConn.lastError()),
        "Expected netIsTimedOut(lastError()) == true on timeout");
}

void testTcpNonBlockingMoveAssignAndErrors() {
  TcpSocket closedSock;
  std::uint8_t byte = 0;
  check(!closedSock.recvAll(&byte, 1),
        "recvAll on closed socket must return false");
  check(closedSock.lastError() == NET_ERR_BADF,
        "recvAll on closed socket must set NET_ERR_BADF (distinct from EOF)");

  TcpSocket invalidTarget;
  check(!invalidTarget.connectTo(SockAddr()),
        "connectTo invalid SockAddr must return false");
  check(invalidTarget.lastError() == NET_ERR_INVAL,
        "connectTo invalid SockAddr must set NET_ERR_INVAL");
  check(!invalidTarget.isValid(),
        "connectTo invalid SockAddr must leave socket closed");

  // Move assignment onto an already-open socket must close old fd cleanly.
  TcpSocket a;
  TcpSocket b;
  check(a.openSocket(), "openSocket a failed");
  check(b.openSocket(), "openSocket b failed");
  SocketHandle originalA = a.nativeSocket();
  b = std::move(a);
  check(!a.isValid(), "Moved-from socket after move-assign must be invalid");
  check(b.isValid() && b.nativeSocket() == originalA,
        "Move-assigned socket must take ownership of source fd");

  // Find a currently unused port by binding then closing a temporary listener.
  TcpSocket probeListener;
  std::uint16_t refusedPort =
      bindTcpListenerOnAvailablePort(probeListener, 18350, 18450);
  check(refusedPort != 0, "Failed to reserve ephemeral probe port");
  probeListener.closeSocket();

  TcpSocket refusedClient;
  check(!refusedClient.connectTo(SockAddr::loopback(refusedPort)),
        "connectTo closed port must fail");
  check(!refusedClient.isValid(),
        "Failed auto-opened connectTo must close fd_");
  check(refusedClient.lastError() != 0,
        "Failed connectTo must record OS error");

  TcpSocket listener1;
  std::uint16_t port = bindTcpListenerOnAvailablePort(listener1, 18460, 18560);
  check(port != 0, "Failed to bind listener1");

  TcpSocket listener2;
  check(!listener2.createListener(port, 8),
        "Duplicate TCP listener on same port must fail");
  check(!listener2.isValid(), "Failed createListener must leave socket closed");
  check(listener2.lastError() != 0,
        "Failed createListener must preserve OS error");

  TcpSocket client;
  check(client.connectTo(SockAddr::loopback(port)),
        "Non-blocking test client connectTo failed");
  SockAddr peerAddr;
  TcpSocket serverConn = listener1.acceptClient(peerAddr);
  check(serverConn.isValid(), "Non-blocking test acceptClient failed");
  check(serverConn.setNonBlocking(true), "setNonBlocking(true) failed");
  check(!serverConn.recvAll(&byte, 1),
        "Non-blocking recvAll with no data must return false");
  check(netIsWouldBlock(serverConn.lastError()),
        "Expected netIsWouldBlock(lastError()) == true");
}

} // namespace

int main() {
  NetGuard guard;
  testSockAddr();
  testTcpLoopbackTransferAndEof();
  testTcpRecvTimeout();
  testTcpNonBlockingMoveAssignAndErrors();
  std::cout << "[PASS] test_tcp\n";
  return 0;
}
