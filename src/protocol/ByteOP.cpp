#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef _WIN32
  #include <winsock2.h>
#else
  #include <netinet/in.h>
#endif
#include <protocol/ByteOP.hpp>

// ============================================================================
// ByteOP (ByteRead & ByteWrite) — Tuần tự hóa nhị phân chuẩn Big-Endian
// ============================================================================
// Giải thích khi vấn đáp:
// 1. Tại sao không truyền thẳng struct C++ qua socket (ví dụ send(&myStruct, sizeof(...)))?
//    - Vì mỗi trình biên dịch chèn byte đệm (struct padding) khác nhau.
//    - Vì CPU Intel/AMD lưu số theo Little-Endian (byte thấp đứng trước), trong khi
//      quy chuẩn mạng Internet bắt buộc dùng Big-Endian (Network Byte Order - byte cao đứng trước).
//    - Vì std::string chỉ chứa con trỏ địa chỉ RAM, truyền con trỏ sang máy khác sẽ vô nghĩa!
// 2. ByteWrite đóng gói từng trường ra mảng byte chuẩn Big-Endian; ByteRead đọc ngược lại
//    có kiểm tra biên (remaining() < len) để không bao giờ bị lỗi tràn bộ đệm (Buffer Over-read).

ByteRead::ByteRead(const std::vector<std::uint8_t> &buf) noexcept
    : ByteRead(buf.data(), buf.size()) {}

// ByteRead chỉ giữ con trỏ nhìn vào vùng đệm có sẵn (non-owning view) + con trỏ vị trí offset_,
// giúp tránh phải copy lại mảng byte khi vừa nhận từ socket về.
ByteRead::ByteRead(const void *data, std::size_t size) noexcept {
  if (data == nullptr || size == 0)
    return;
  data_ = reinterpret_cast<const std::uint8_t *>(data);
  size_ = size;
}

std::size_t ByteRead::offset() const noexcept { return offset_; }

// Số byte còn lại chưa đọc trong gói tin.
std::size_t ByteRead::remaining() const noexcept {
  if (data_ == nullptr)
    return 0;
  return size_ - offset_;
}

// Bỏ qua `len` byte (trả false nếu không đủ byte để nhảy qua).
bool ByteRead::skip(std::size_t len) {
  if (remaining() < len)
    return false;
  offset_ += len;
  return true;
}

// Đọc 1 byte (8-bit): không cần đảo thứ tự byte.
bool ByteRead::readU8(std::uint8_t &out) {
  return readBytes(&out, sizeof(out));
}

// Đọc số nguyên 2 byte (16-bit, ví dụ số cổng TCP) và đổi từ Big-Endian về CPU bằng ntohs().
bool ByteRead::readU16(std::uint16_t &out) {
  if (!readBytes(&out, sizeof(out)))
    return false;
  out = ntohs(out);
  return true;
}

// Đọc số nguyên 4 byte (32-bit, ví dụ PeerId, PayloadLength, CRC32) và đổi bằng ntohl().
bool ByteRead::readU32(std::uint32_t &out) {
  if (!readBytes(&out, sizeof(out)))
    return false;
  out = ntohl(out);
  return true;
}

// Đọc số nguyên 8 byte (64-bit, ví dụ FileSize, Offset truyền file > 4 GB):
// Ghép từ 32-bit cao (hi) và 32-bit thấp (lo) để không phụ thuộc hàm ntohll riêng của từng HĐH.
// Nếu đọc nửa chừng thất bại, khôi phục offset_ về vị trí ban đầu (rollback).
bool ByteRead::readU64(std::uint64_t &out) {
  const std::size_t savedOffset = offset_;
  std::uint32_t hi = 0;
  std::uint32_t lo = 0;
  if (!readU32(hi) || !readU32(lo)) {
    offset_ = savedOffset;
    return false;
  }
  out = (static_cast<std::uint64_t>(hi) << 32) | static_cast<std::uint64_t>(lo);
  return true;
}

// Hàm đọc mảng byte gốc có kiểm tra tràn biên an toàn.
bool ByteRead::readBytes(void *dst, std::size_t len) {
  if (len == 0) {
    return true;
  }
  if (!dst || remaining() < len) {
    return false;
  }
  std::memcpy(dst, data_ + offset_, len);
  offset_ += len;
  return true;
}

// Đọc chuỗi theo định dạng Length-Prefixed: [2 byte độ dài N (Big-Endian)] + [N byte nội dung UTF-8].
// Nếu độ dài N vượt quá giới hạn cho phép (maxLen) hoặc gói tin bị cắt cụt (remaining() < len),
// hàm trả offset_ về đúng vị trí cũ và báo lỗi false ngay.
bool ByteRead::readString(std::string &str, std::size_t maxLen) {
  const std::size_t savedOffset = offset_; // Lưu vị trí trước khi đọc
  std::uint16_t len = 0;
  if (!readU16(len)) {
    return false; // readU16 fail thì offset_ chưa tăng -> KHÔNG được trừ 2
  }
  if (len > maxLen || remaining() < len) {
    offset_ = savedOffset; // Rollback lại 2 byte đã đọc cho len
    return false;
  }
  str.assign(reinterpret_cast<const char *>(data_ + offset_), len);
  offset_ += len;
  return true;
}

// Ghi 1 byte vào cuối mảng động data_.
void ByteWrite::writeU8(std::uint8_t value) { data_.push_back(value); }

// Đổi số 16-bit sang Big-Endian bằng htons() rồi ghi 2 byte.
void ByteWrite::writeU16(std::uint16_t value) {
  value = htons(value);
  writeBytes(&value, sizeof(value));
}

// Đổi số 32-bit sang Big-Endian bằng htonl() rồi ghi 4 byte.
void ByteWrite::writeU32(std::uint32_t value) {
  value = htonl(value);
  writeBytes(&value, sizeof(value));
}

// Ghi số 64-bit theo thứ tự Big-Endian: đẩy 32-bit cao trước, 32-bit thấp sau.
void ByteWrite::writeU64(std::uint64_t value) {
  writeU32(static_cast<std::uint32_t>(value >> 32));
  writeU32(static_cast<std::uint32_t>(value & 0xFFFFFFFFu));
}

// Ghi chuỗi Length-Prefixed: ghi 2 byte độ dài (tối đa 65535 byte) rồi nối mảng byte UTF-8 theo sau.
void ByteWrite::writeString(const std::string &str) {
  // Dùng toán tử ? : thay vì std::min để tránh đụng macro min() của winsock2.h trên Windows
  const std::size_t len = (str.size() > 65535u) ? 65535u : str.size();
  writeU16(static_cast<std::uint16_t>(len));
  writeBytes(str.data(), len);
}

// Nối `len` byte thô vào cuối buffer.
void ByteWrite::writeBytes(const void *data, std::size_t len) {
  assert(len == 0 || data != nullptr);
  if (data == nullptr || len == 0) {
    return;
  }
  const std::uint8_t *tmp = reinterpret_cast<const std::uint8_t *>(data);
  data_.insert(data_.end(), tmp, tmp + len);
}

void ByteWrite::reserve(std::size_t capacity) { data_.reserve(capacity); }
void ByteWrite::clear() noexcept { data_.clear(); }
const std::vector<std::uint8_t> &ByteWrite::buffer() const noexcept {
  return data_;
}
const std::uint8_t *ByteWrite::data() const noexcept { return data_.data(); }

std::size_t ByteWrite::size() const noexcept { return data_.size(); }
