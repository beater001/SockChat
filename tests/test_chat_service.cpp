#include "platform/NetGuard.hpp"
#include "protocol/TcpAcceptor.hpp"
#include "protocol/chat/ChatService.hpp"
#include <iostream>

// TODO(Trọng): Add integration tests on loopback (127.0.0.1) for:
// 1. Two-peer handshake (ChatHello -> ChatHelloAck) and bidirectional messaging.
// 2. Three-peer scenario (Quan, Minh, Huy): Minh chatting with Huy while Quan sends
//    2 messages -> unread == 2 -> Minh switches openChat(Quan) -> replays 2 unread
//    messages and resets unreadCount == 0.
// 3. /leave sends ChatBye and resets currentPartner on both sides.
// 4. Abrupt peer socket close / handlePeerOffline notice & cleanup.
// 5. sanitizeChatText strips ANSI escape sequences and control characters.

int main() {
  NetGuard netGuard;
  if (!netGuard.ok)
    return 1;

  std::cout << "[TODO] test_chat_service scaffold ready for Trọng.\n";
  return 0;
}
