#include "platform/NetGuard.hpp"
#include "protocol/TcpAcceptor.hpp"
#include "protocol/file/Crc32.hpp"
#include "protocol/file/FilePacket.hpp"
#include "protocol/file/FileTransferService.hpp"
#include <iostream>

// TODO(Long): Add unit & integration tests for:
// 1. Crc32 known vector check ("123456789" -> 0xCBF43926).
// 2. FileMetaPacket, FileChunkPacket, FileEndPacket, FileCancelPacket, FileAckPacket
//    round-trip and malformed/bounds checks.
// 3. sanitizeFileName ("../../etc/passwd" -> "passwd", "C:\\a\\b.txt" -> "b.txt").
// 4. End-to-end TCP file transfer (0-byte file, >512KB multi-chunk file,
//    duplicate filename -> "name (1).ext").
// 5. Interrupted transfer / FileCancel / CRC mismatch -> verifies .part file is deleted!

int main() {
  NetGuard netGuard;
  if (!netGuard.ok)
    return 1;

  std::cout << "[TODO] test_file_transfer scaffold ready for Long.\n";
  return 0;
}
