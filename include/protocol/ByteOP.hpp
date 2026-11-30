#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
class ByteRead {
  // ntohs/ntohl
  void readU8(const std::uint8_t &);
  void readU16(const std::uint16_t &);
  void readU32(const std::uint32_t &);
  void read8yte(const void *, const std::size_t &);
  void readString(const std::string &);

private:
  std::vector<std::uint8_t> data;
};
class ByteWrite {
  void writeU8(const std::uint8_t &);
  void writeU16(const std::uint16_t &);
  void writeU32(const std::uint32_t &);
  void writeByte(const void *, const std::size_t &);
  void writeString(const std::string &);

private:
  std::vector<std::uint8_t> data;

  //    htons/htonl
};
