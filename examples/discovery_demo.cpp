#include "net/TcpSocket.hpp"
#include "platform/NetGuard.hpp"
#include "platform/NetPlatform.hpp"
#include "protocol/discovery/DiscoveryService.hpp"
#include <cstdint>
#include <exception>
#include <iostream>
#include <mutex>
#include <string>

namespace {

void printNotice(std::mutex &ioMutex, const std::string &msg) {
  std::lock_guard<std::mutex> lock(ioMutex);
  std::cout << "\r\033[K" << msg << "\n> " << std::flush;
}

void printHelp(std::mutex &ioMutex) {
  std::lock_guard<std::mutex> lock(ioMutex);
  std::cout << "Commands:\n"
            << "  /list                 Show online peers\n"
            << "  /status <online|away> Change your status\n"
            << "  /me                   Show your own peer info\n"
            << "  /help                 Show this help\n"
            << "  /quit                 Exit cleanly (send Offline)\n";
}

void printUsage(const char *prog) {
  std::cout << "Usage: " << prog
            << " [--name <name>] [--port <tcpPort>] [--udp-port <udpPort>]"
            << " [--broadcast <ip>]\n";
}

bool parsePort(const std::string &raw, std::uint16_t &outPort) {
  try {
    std::size_t idx = 0;
    const int val = std::stoi(raw, &idx);
    if (idx != raw.size() || val < 0 || val > 65535)
      return false;
    outPort = static_cast<std::uint16_t>(val);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

} // namespace

int main(int argc, char *argv[]) {
  NetGuard netGuard;
  if (!netGuard.ok) {
    std::cerr << "[!] Network initialization failed\n";
    return 1;
  }

  DiscoveryConfig cfg;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      printUsage(argv[0]);
      return 0;
    }
    if (i + 1 >= argc) {
      std::cerr << "[!] Missing value for " << arg << "\n";
      printUsage(argv[0]);
      return 1;
    }
    if (arg == "--name") {
      cfg.localName = argv[++i];
    } else if (arg == "--port") {
      if (!parsePort(argv[++i], cfg.localTcpPort)) {
        std::cerr << "[!] Invalid TCP port\n";
        return 1;
      }
    } else if (arg == "--udp-port") {
      if (!parsePort(argv[++i], cfg.udpPort) || cfg.udpPort == 0) {
        std::cerr << "[!] Invalid UDP port\n";
        return 1;
      }
    } else if (arg == "--broadcast") {
      cfg.broadcastIp = argv[++i];
    } else {
      std::cerr << "[!] Unknown argument: " << arg << "\n";
      printUsage(argv[0]);
      return 1;
    }
  }

  TcpSocket tcpGuard;
  if (cfg.localTcpPort != 0 && !tcpGuard.createListener(cfg.localTcpPort, 8)) {
    std::cerr << "[!] Cannot bind TCP port " << cfg.localTcpPort << "\n";
    return 1;
  }

  std::mutex ioMutex;
  DiscoveryService discovery(cfg);
  discovery.setCallbacks({
      [&](const PeerInfo &p) {
        printNotice(ioMutex, "[+] " + p.name + " (" + p.ip + ":" +
                                 std::to_string(p.tcpPort) + ") -> " +
                                 peerStatusToString(p.status));
      },
      [&](const PeerInfo &p) {
        printNotice(ioMutex, "[-] " + p.name + " (" + p.ip + ") went offline");
      },
      [&](const PeerInfo &p) {
        printNotice(ioMutex, "[~] " + p.name + " changed status to " +
                                 peerStatusToString(p.status));
      },
      [&](const std::string &err) {
        printNotice(ioMutex, "[!] Discovery error: " + err);
      },
  });

  if (!discovery.start()) {
    std::cerr << "[!] Failed to start UDP discovery on port " << cfg.udpPort
              << "\n";
    return 1;
  }

  {
    std::lock_guard<std::mutex> lock(ioMutex);
    std::cout << "[*] Peer ID : " << discovery.localPeerId() << "\n"
              << "[*] Name    : " << cfg.localName << "\n"
              << "[*] TCP Port: " << cfg.localTcpPort << "\n"
              << "[*] UDP Port: " << cfg.udpPort << " (broadcast "
              << cfg.broadcastIp << ")\n"
              << "Type /help for commands.\n> " << std::flush;
  }

  std::string line;
  while (std::getline(std::cin, line)) {
    if (line == "/quit") {
      break;
    } else if (line == "/help") {
      printHelp(ioMutex);
    } else if (line == "/me") {
      std::lock_guard<std::mutex> lock(ioMutex);
      std::cout << "  Name=" << cfg.localName
                << " PeerId=" << discovery.localPeerId()
                << " TcpPort=" << cfg.localTcpPort
                << " Status=" << peerStatusToString(discovery.localStatus())
                << "\n";
    } else if (line == "/list") {
      const auto peers = discovery.getOnlinePeers();
      std::lock_guard<std::mutex> lock(ioMutex);
      if (peers.empty()) {
        std::cout << "(No other peers online)\n";
      } else {
        for (std::size_t i = 0; i < peers.size(); ++i) {
          std::cout << "  " << (i + 1) << ". " << peers[i].name << "  ("
                    << peers[i].ip << ":" << peers[i].tcpPort << ")  ["
                    << peerStatusToString(peers[i].status) << "]\n";
        }
      }
    } else if (line == "/status online") {
      discovery.setStatus(PeerStatus::Online);
      std::lock_guard<std::mutex> lock(ioMutex);
      std::cout << "[*] Your status is now online\n";
    } else if (line == "/status away") {
      discovery.setStatus(PeerStatus::Away);
      std::lock_guard<std::mutex> lock(ioMutex);
      std::cout << "[*] Your status is now away\n";
    } else if (!line.empty()) {
      std::lock_guard<std::mutex> lock(ioMutex);
      std::cout << "[!] Unknown command. Type /help\n";
    }
    std::lock_guard<std::mutex> lock(ioMutex);
    std::cout << "> " << std::flush;
  }

  discovery.stop();
  return 0;
}
