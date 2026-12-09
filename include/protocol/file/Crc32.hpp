#pragma once
#include <cstddef>
#include <cstdint>

// Incremental IEEE 802.3 CRC-32 checksum helper (polynomial 0xEDB88320).
class Crc32 {
public:
  void update(const void *data, std::size_t len) noexcept {
    if (data == nullptr || len == 0)
      return;
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < len; ++i) {
      crc_ ^= bytes[i];
      for (int bit = 0; bit < 8; ++bit) {
        const std::uint32_t mask = 0u - (crc_ & 1u);
        crc_ = (crc_ >> 1u) ^ (0xEDB88320u & mask);
      }
    }
  }

  std::uint32_t value() const noexcept { return crc_ ^ 0xFFFFFFFFu; }

  void reset() noexcept { crc_ = 0xFFFFFFFFu; }

private:
  std::uint32_t crc_ = 0xFFFFFFFFu;
};
