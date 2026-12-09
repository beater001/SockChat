#include "platform/NetGuard.hpp"
#include "protocol/TcpAcceptor.hpp"
#include "protocol/chat/ChatService.hpp"
#include "protocol/discovery/DiscoveryService.hpp"
#include "protocol/file/FileTransferService.hpp"
#include "ui/ConsoleUI.hpp"
#include <iostream>

// TODO(Thịnh): Implement the full CLI application in src/main.cpp:
// 1. Parse CLI flags: --name <name>, --port <tcpPort> (auto 5000..5030 if omitted),
//    --udp-port <port> (default 45454), --broadcast <ip>, --downloads <dir>, --help.
// 2. Install SIGINT / SetConsoleCtrlHandler setting g_running = false for clean exit.
// 3. Bind TcpSocket listener first so actual localTcpPort is known before Discovery.
// 4. Instantiate ChatService, FileTransferService, TcpAcceptor, DiscoveryService
//    and wire all callbacks to ConsoleUI & ChatService::handlePeerOffline.
// 5. Start TcpAcceptor, then DiscoveryService, print startup info & "> " prompt.
// 6. Command loop via ConsoleUI::readLine():
//    - /list
//    - /chat <name|number> (check duplicates, switch/connect, print unread replay)
//    - /send <file> (trim & unquote "...", require active partner, sendFileAsync)
//    - /leave
//    - /status <online|away>
//    - /help
//    - /quit
//    - <text> (ChatService::sendMessage -> ConsoleUI::printSubmittedLine)
// 7. Graceful shutdown order:
//    DiscoveryService::stop() -> ChatService::beginShutdown() ->
//    FileTransferService::beginShutdown() -> TcpAcceptor::stop() ->
//    ChatService::stop() -> FileTransferService::stop().

int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;

  NetGuard netGuard;
  if (!netGuard.ok) {
    std::cerr << "[!] Network initialization failed\n";
    return 1;
  }

  std::cout << "[*] SockChat scaffold ready (TODO: wire main CLI loop).\n";
  return 0;
}
