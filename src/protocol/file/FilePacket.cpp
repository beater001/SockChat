#include "protocol/file/FilePacket.hpp"

// TODO(Long): Implement FileMetaPacket, FileChunkPacket, FileEndPacket,
// FileCancelPacket, and FileAckPacket using ByteOP (including writeU64/readU64).

void FileMetaPacket::encodePayload(ByteWrite &out) const {
  // TODO(Long):
  // 1. out.writeU64(transferId)
  // 2. out.writeU64(fileSize)
  // 3. out.writeU32(senderPeerId)
  // 4. out.writeString(senderName truncated to DISCOVERY_NAME_SIZE)
  // 5. out.writeString(fileName truncated to MAX_FILE_NAME_LENGTH)
  (void)out;
}

bool FileMetaPacket::decodePayload(ByteRead &in) {
  // TODO(Long): Read fields in exact order; validate transferId != 0,
  // !fileName.empty(), and in.remaining() == 0.
  (void)in;
  return false;
}

void FileChunkPacket::encodePayload(ByteWrite &out) const {
  // TODO(Long):
  // 1. out.writeU64(transferId)
  // 2. out.writeU64(offset)
  // 3. Clamp len to MAX_FILE_CHUNK_SIZE; out.writeU32(len); out.writeBytes(data.data(), len)
  (void)out;
}

bool FileChunkPacket::decodePayload(ByteRead &in) {
  // TODO(Long): Read transferId (U64), offset (U64), dataLen (U32),
  // reject if dataLen > MAX_FILE_CHUNK_SIZE or remaining() < dataLen,
  // read dataLen bytes into tmp vector, verify in.remaining() == 0.
  (void)in;
  return false;
}

void FileEndPacket::encodePayload(ByteWrite &out) const {
  // TODO(Long): out.writeU64(transferId); out.writeU64(totalBytes); out.writeU32(crc32);
  (void)out;
}

bool FileEndPacket::decodePayload(ByteRead &in) {
  // TODO(Long): Read transferId, totalBytes, crc32; verify in.remaining() == 0.
  (void)in;
  return false;
}

void FileCancelPacket::encodePayload(ByteWrite &out) const {
  // TODO(Long): out.writeU64(transferId);
  (void)out;
}

bool FileCancelPacket::decodePayload(ByteRead &in) {
  // TODO(Long): Read transferId; verify in.remaining() == 0.
  (void)in;
  return false;
}

void FileAckPacket::encodePayload(ByteWrite &out) const {
  // TODO(Long):
  // out.writeU64(transferId);
  // out.writeU8(static_cast<std::uint8_t>(status));
  // out.writeString(message truncated to MAX_FILE_ACK_MESSAGE_LENGTH);
  (void)out;
}

bool FileAckPacket::decodePayload(ByteRead &in) {
  // TODO(Long): Read transferId (U64), rawStatus (U8 <= Cancelled),
  // message (readString <= MAX_FILE_ACK_MESSAGE_LENGTH), verify remaining() == 0.
  (void)in;
  return false;
}
