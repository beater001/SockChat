#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class ByteRead {
public:
  ByteRead(const void *data, std::size_t size) noexcept;
  explicit ByteRead(const std::vector<std::uint8_t> &buf) noexcept;

  bool readU8(std::uint8_t &out);
  bool readU16(std::uint16_t &out);
  bool readU32(std::uint32_t &out);
  bool readU64(std::uint64_t &out);
  bool readBytes(void *out, std::size_t len);
  bool readFixedString(std::string &out, std::size_t fixedLen);
  bool readString(std::string &out); // uint16_t length-prefixed

  bool skip(std::size_t len);
  std::size_t offset() const noexcept;
  std::size_t remaining() const noexcept;

private:
  const std::uint8_t *data_ = nullptr;
  std::size_t size_ = 0;
  std::size_t offset_ = 0;
};

class ByteWrite {
public:
  void writeU8(std::uint8_t value);
  void writeU16(std::uint16_t value);
  void writeU32(std::uint32_t value);
  void writeU64(std::uint64_t value);
  void writeBytes(const void *data, std::size_t len);
  void writeFixedString(const std::string &str, std::size_t fixedLen);
  void writeString(const std::string &str); // uint16_t length-prefixed

  void reserve(std::size_t capacity);
  void clear() noexcept;
  const std::vector<std::uint8_t> &buffer() const noexcept;
  const std::uint8_t *data() const noexcept;
  std::size_t size() const noexcept;

private:
  std::vector<std::uint8_t> data_;
  
};