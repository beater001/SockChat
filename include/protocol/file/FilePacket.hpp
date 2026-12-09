#pragma once
#include "protocol/Packet.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

inline constexpr std::size_t DEFAULT_FILE_CHUNK_SIZE = 32u * 1024u; // 32 KB
inline constexpr std::size_t MAX_FILE_CHUNK_SIZE = 64u * 1024u;     // 64 KB
inline constexpr std::size_t MAX_FILE_NAME_LENGTH = 512u;
inline constexpr std::size_t MAX_FILE_ACK_MESSAGE_LENGTH = 256u;

static_assert(MAX_FILE_CHUNK_SIZE + 64u <= MAX_PACKET_PAYLOAD_SIZE,
              "MAX_FILE_CHUNK_SIZE must fit inside MAX_PACKET_PAYLOAD_SIZE");

enum class FileAckStatus : std::uint8_t {
  Ok = 0x00,
  IoError = 0x01,
  SizeMismatch = 0x02,
  CrcMismatch = 0x03,
  Cancelled = 0x04,
};

inline const char *fileAckStatusToString(FileAckStatus status) noexcept {
  switch (status) {
  case FileAckStatus::Ok:
    return "OK";
  case FileAckStatus::IoError:
    return "IO_ERROR";
  case FileAckStatus::SizeMismatch:
    return "SIZE_MISMATCH";
  case FileAckStatus::CrcMismatch:
    return "CRC_MISMATCH";
  case FileAckStatus::Cancelled:
    return "CANCELLED";
  default:
    return "UNKNOWN";
  }
}

// Wire format Payload for FileMeta (0x20):
// TransferId(8B, BE) | FileSize(8B, BE) | SenderPeerId(4B, BE) |
// SenderName(2B len + <=32B) | FileName(2B len + <=512B)
class FileMetaPacket : public Packet {
public:
  std::uint64_t transferId = 0;
  std::uint64_t fileSize = 0;
  std::uint32_t senderPeerId = 0;
  std::string senderName;
  std::string fileName;

  PacketType getType() const noexcept override { return PacketType::FileMeta; }
  void encodePayload(ByteWrite &out) const override;
  // Validates transferId != 0, senderName <= DISCOVERY_NAME_SIZE,
  // !fileName.empty() && fileName <= MAX_FILE_NAME_LENGTH, and remaining() == 0.
  bool decodePayload(ByteRead &in) override;
};

// Wire format Payload for FileChunk (0x21):
// TransferId(8B, BE) | Offset(8B, BE) | DataLen(4B, BE) | RawBytes(DataLen)
class FileChunkPacket : public Packet {
public:
  std::uint64_t transferId = 0;
  std::uint64_t offset = 0;
  std::vector<std::uint8_t> data;

  PacketType getType() const noexcept override { return PacketType::FileChunk; }
  void encodePayload(ByteWrite &out) const override;
  // Validates dataLen <= MAX_FILE_CHUNK_SIZE, exact byte availability, and
  // remaining() == 0.
  bool decodePayload(ByteRead &in) override;
};

// Wire format Payload for FileEnd (0x23):
// TransferId(8B, BE) | TotalBytes(8B, BE) | Crc32(4B, BE)
class FileEndPacket : public Packet {
public:
  std::uint64_t transferId = 0;
  std::uint64_t totalBytes = 0;
  std::uint32_t crc32 = 0;

  PacketType getType() const noexcept override { return PacketType::FileEnd; }
  void encodePayload(ByteWrite &out) const override;
  bool decodePayload(ByteRead &in) override;
};

// Wire format Payload for FileCancel (0x24):
// TransferId(8B, BE)
class FileCancelPacket : public Packet {
public:
  std::uint64_t transferId = 0;

  PacketType getType() const noexcept override {
    return PacketType::FileCancel;
  }
  void encodePayload(ByteWrite &out) const override;
  bool decodePayload(ByteRead &in) override;
};

// Wire format Payload for FileAck (0x22):
// TransferId(8B, BE) | Status(1B) | Message(2B len + <=256B)
class FileAckPacket : public Packet {
public:
  std::uint64_t transferId = 0;
  FileAckStatus status = FileAckStatus::Ok;
  std::string message;

  PacketType getType() const noexcept override { return PacketType::FileAck; }
  void encodePayload(ByteWrite &out) const override;
  // Validates status in FileAckStatus range, message <= MAX_FILE_ACK_MESSAGE_LENGTH,
  // and remaining() == 0.
  bool decodePayload(ByteRead &in) override;
};
