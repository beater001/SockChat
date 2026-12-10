#pragma once
#include <cstddef>
#include <cstdint>

// ============================================================================
// Crc32 — Thuật toán băm kiểm tra toàn vẹn dữ liệu chuẩn IEEE 802.3 (Ethernet/ZIP)
// ============================================================================
// Giải thích dễ hiểu khi vấn đáp:
// - Khi gửi file nhiều MB qua mạng, bên nhận cần biết chắc chắn file lưu xuống ổ cứng
//   giống hệt 100% từng bit so với file gốc bên gửi.
// - Crc32 hoạt động giống "dấu vân tay 32-bit cộng dồn" (incremental):
//   + Bắt đầu với giá trị khởi tạo 0xFFFFFFFF.
//   + Mỗi khi gửi hoặc nhận xong 1 mảnh 32 KB, gọi update(chunk, len) để trộn tiếp
//     các byte mới vào bằng phép XOR và đa thức chuẩn 0xEDB88320 (không cần nạp cả file
//     hàng GB vào RAM cùng lúc!).
//   + Cuối cùng gọi value() (đảo bit với 0xFFFFFFFF) để lấy mã CRC-32 đem đối chiếu
//     trong gói FileEndPacket. Chỉ cần sai 1 bit cũng cho ra mã CRC-32 khác hẳn!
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
