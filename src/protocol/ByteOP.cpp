#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef _WIN32
  #include <winsock2.h>
#else
  #include <netinet/in.h>
#endif
#include <protocol/ByteOP.hpp>
ByteRead::ByteRead(const std::vector<std::uint8_t> &buf) noexcept
    : ByteRead(buf.data(), buf.size()) {}
ByteRead::ByteRead(const void *data, std::size_t size) noexcept {
  if (data == nullptr || size == 0)
    return;
  data_ = reinterpret_cast<const std::uint8_t *>(data);
  size_ = size;
}

std::size_t ByteRead::remaining() const noexcept {
  if (data_ == nullptr)
    return 0;
  return size_ - offset_;
}
bool ByteRead::readU8(std::uint8_t &out) {
  return readBytes(&out, sizeof(out));
}
bool ByteRead::readU16(std::uint16_t &out) {
  if (!readBytes(&out, sizeof(out)))
    return false;
  out = ntohs(out);
  return true;
}
bool ByteRead::readU32(std::uint32_t &out) {
  if (!readBytes(&out, sizeof(out)))
    return false;
  out = ntohl(out);
  return true;
}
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

void ByteWrite::writeU8(std::uint8_t value) { data_.push_back(value); }
void ByteWrite::writeU16(std::uint16_t value) {
  value = htons(value);
  writeBytes(&value, sizeof(value));
}
void ByteWrite::writeU32(std::uint32_t value) {
  value = htonl(value);
  writeBytes(&value, sizeof(value));
}

void ByteWrite::writeString(const std::string &str) {
  // Dùng toán tử ? : thay vì std::min để tránh đụng macro min() của winsock2.h trên Windows
  const std::size_t len = (str.size() > 65535u) ? 65535u : str.size();
  writeU16(static_cast<std::uint16_t>(len));
  writeBytes(str.data(), len);
}


void ByteWrite::writeBytes(const void *data, std::size_t len) {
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
