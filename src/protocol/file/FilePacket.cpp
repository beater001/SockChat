#include "protocol/file/FilePacket.hpp"
#include <utility>

// ============================================================================
// FilePacket — Bộ 5 gói tin điều khiển quy trình truyền File qua TCP
// ============================================================================
// Luồng hội thoại chuẩn của 1 phiên gửi file:
//   Bên Gửi                                      Bên Nhận
//     |--- 1. FileMeta (0x20: tên, kích thước) --->| (Tạo file tạm <tên>.part)
//     |--- 2. FileChunk (0x21: mảnh 0..32KB) ----->| (Ghi vào .part + cộng CRC32)
//     |--- 2. FileChunk (0x21: mảnh 32..64KB) ---->| (Ghi vào .part + cộng CRC32)
//     |--- 3. FileEnd (0x23: tổng byte + CRC32) -->| (Đối chiếu khớp -> đổi .part thành tên thật)
//     |<-- 4. FileAck (0x22: Ok hoặc mã lỗi) ------| (Chốt kết quả cuối cùng)
//   (Nếu bên gửi gặp lỗi đọc đĩa hoặc tắt app giữa chừng -> gửi FileCancel 0x24 để bên nhận xóa .part)

namespace {

// Cắt chuỗi không vượt quá maxLen (tránh dùng std::min để không đụng macro min của Windows).
std::string clampString(const std::string &s, std::size_t maxLen) {
  return (s.size() > maxLen) ? s.substr(0, maxLen) : s;
}

// Kiểm tra mã kết quả trả về trong FileAck có thuộc 5 trạng thái hợp lệ hay không.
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

// --- 1. FileMetaPacket (0x20): Khai báo thông tin file trước khi truyền ---
// Payload: TransferId(8B) | FileSize(8B) | SenderPeerId(4B) | SenderName(<=32B) | FileName(<=512B)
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

  // Bắt buộc transferId khác 0 và tên file không được rỗng (fileSize == 0 vẫn hợp lệ cho file rỗng!)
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

// --- 2. FileChunkPacket (0x21): Chở một mảnh dữ liệu nhị phân của file ---
// Payload: TransferId(8B) | Offset(8B - vị trí byte bắt đầu) | DataLen(4B) | RawBytes(DataLen)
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

  // Kiểm tra giới hạn mảnh <= 64 KB và số byte còn lại khớp khít dataLen TRƯỚC khi cấp phát RAM.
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

// --- 3. FileEndPacket (0x23): Chốt tổng số byte đã gửi và mã kiểm tra CRC-32 ---
// Payload: TransferId(8B) | TotalBytes(8B) | Crc32(4B)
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

// --- 4. FileCancelPacket (0x24): Báo hủy phiên truyền giữa chừng ---
// Payload: TransferId(8B)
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

// --- 5. FileAckPacket (0x22): Bên nhận báo kết quả lưu file về cho bên gửi ---
// Payload: TransferId(8B) | Status(1B) | Message(<=256B mô tả lỗi nếu có)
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
