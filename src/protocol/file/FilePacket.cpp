#include "protocol/file/FilePacket.hpp"
#include <utility>

namespace {

// Clamps a string to maxLen without relying on std::min (avoids Windows min()
// macro collisions).
std::string clampString(const std::string &s, std::size_t maxLen) {
  return (s.size() > maxLen) ? s.substr(0, maxLen) : s;
}

bool isValidFileAckStatus(std::uint8_t raw) noexcept {
  switch (static_cast<FileAckStatus>(raw)) {
  case FileAckStatus::Ok:
  case FileAckStatus::IoError:
  case FileAckStatus::SizeMismatch:
  case FileAckStatus::CrcMismatch:
  case FileAckStatus::Cancelled:
    return true;
  }
  return false;
}

} // namespace

void FileMetaPacket::encodePayload(ByteWrite &out) const {
  out.writeU64(transferId);
  out.writeU64(fileSize);
  out.writeU32(senderPeerId);
  out.writeString(clampString(senderName, DISCOVERY_NAME_SIZE));
  out.writeString(clampString(fileName, MAX_FILE_NAME_LENGTH));
}

bool FileMetaPacket::decodePayload(ByteRead &in) {
  std::uint64_t decodedTransferId = 0;
  std::uint64_t decodedFileSize = 0;
  std::uint32_t decodedSenderPeerId = 0;
  std::string decodedSenderName;
  std::string decodedFileName;

  if (!in.readU64(decodedTransferId) || !in.readU64(decodedFileSize) ||
      !in.readU32(decodedSenderPeerId) ||
      !in.readString(decodedSenderName, DISCOVERY_NAME_SIZE) ||
      !in.readString(decodedFileName, MAX_FILE_NAME_LENGTH)) {
    return false;
  }

  if (decodedTransferId == 0 || decodedFileName.empty() ||
      in.remaining() != 0) {
    return false;
  }

  transferId = decodedTransferId;
  fileSize = decodedFileSize;
  senderPeerId = decodedSenderPeerId;
  senderName = std::move(decodedSenderName);
  fileName = std::move(decodedFileName);
  return true;
}

void FileChunkPacket::encodePayload(ByteWrite &out) const {
  const std::size_t safeLen =
      (data.size() > MAX_FILE_CHUNK_SIZE) ? MAX_FILE_CHUNK_SIZE : data.size();
  out.writeU64(transferId);
  out.writeU64(offset);
  out.writeU32(static_cast<std::uint32_t>(safeLen));
  if (safeLen > 0) {
    out.writeBytes(data.data(), safeLen);
  }
}

bool FileChunkPacket::decodePayload(ByteRead &in) {
  std::uint64_t decodedTransferId = 0;
  std::uint64_t decodedOffset = 0;
  std::uint32_t dataLen = 0;

  if (!in.readU64(decodedTransferId) || !in.readU64(decodedOffset) ||
      !in.readU32(dataLen)) {
    return false;
  }

  // Reject oversized lengths before resizing to prevent OOM on malformed input.
  if (dataLen > MAX_FILE_CHUNK_SIZE || in.remaining() != dataLen) {
    return false;
  }

  std::vector<std::uint8_t> decodedData(dataLen);
  if (dataLen > 0 && !in.readBytes(decodedData.data(), dataLen)) {
    return false;
  }

  if (in.remaining() != 0) {
    return false;
  }

  transferId = decodedTransferId;
  offset = decodedOffset;
  data = std::move(decodedData);
  return true;
}

void FileEndPacket::encodePayload(ByteWrite &out) const {
  out.writeU64(transferId);
  out.writeU64(totalBytes);
  out.writeU32(crc32);
}

bool FileEndPacket::decodePayload(ByteRead &in) {
  std::uint64_t decodedTransferId = 0;
  std::uint64_t decodedTotalBytes = 0;
  std::uint32_t decodedCrc32 = 0;

  if (!in.readU64(decodedTransferId) || !in.readU64(decodedTotalBytes) ||
      !in.readU32(decodedCrc32) || in.remaining() != 0) {
    return false;
  }

  transferId = decodedTransferId;
  totalBytes = decodedTotalBytes;
  crc32 = decodedCrc32;
  return true;
}

void FileCancelPacket::encodePayload(ByteWrite &out) const {
  out.writeU64(transferId);
}

bool FileCancelPacket::decodePayload(ByteRead &in) {
  std::uint64_t decodedTransferId = 0;
  if (!in.readU64(decodedTransferId) || in.remaining() != 0) {
    return false;
  }
  transferId = decodedTransferId;
  return true;
}

void FileAckPacket::encodePayload(ByteWrite &out) const {
  out.writeU64(transferId);
  out.writeU8(static_cast<std::uint8_t>(status));
  out.writeString(clampString(message, MAX_FILE_ACK_MESSAGE_LENGTH));
}

bool FileAckPacket::decodePayload(ByteRead &in) {
  std::uint64_t decodedTransferId = 0;
  std::uint8_t rawStatus = 0;
  std::string decodedMessage;

  if (!in.readU64(decodedTransferId) || !in.readU8(rawStatus) ||
      !in.readString(decodedMessage, MAX_FILE_ACK_MESSAGE_LENGTH)) {
    return false;
  }

  if (!isValidFileAckStatus(rawStatus) || in.remaining() != 0) {
    return false;
  }

  transferId = decodedTransferId;
  status = static_cast<FileAckStatus>(rawStatus);
  message = std::move(decodedMessage);
  return true;
}
