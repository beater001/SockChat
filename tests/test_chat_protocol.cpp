#include "platform/NetGuard.hpp"
#include "protocol/chat/ChatPacket.hpp"
#include <iostream>

// TODO(Trọng): Add unit tests for:
// 1. ChatHelloPacket & ChatHelloAckPacket round-trip, peerId == 0 rejection,
//    name truncation to DISCOVERY_NAME_SIZE, trailing-byte rejection.
// 2. ChatMessagePacket UTF-8 round-trip, empty message, truncation/malformed check.
// 3. ChatByePacket empty payload check and trailing-byte rejection.

int main() {
  NetGuard netGuard;
  if (!netGuard.ok)
    return 1;

  std::cout << "[TODO] test_chat_protocol scaffold ready for Trọng.\n";
  return 0;
}
