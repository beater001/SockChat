#pragma once
#include "platform/NetPlatform.hpp"

// ============================================================================
// NetGuard — Bộ gác cổng khởi tạo/dọn dẹp thư viện mạng theo mô hình RAII
// ============================================================================
// Giải thích khi vấn đáp:
// - Trên Windows (Winsock2): bắt buộc phải gọi WSAStartup(2.2) trước khi tạo
//   bất kỳ socket nào, và gọi WSACleanup() khi thoát chương trình.
// - Trên Linux/POSIX: cần chặn tín hiệu SIGPIPE (tránh việc gửi dữ liệu vào
//   socket vừa bị bên kia đóng làm hệ điều hành giết chết cả chương trình).
// - Đặt vào struct RAII giúp khi hàm main() kết thúc ở bất kỳ nhánh return nào,
//   destructor ~NetGuard() cũng tự động dọn dẹp sạch sẽ, không bao giờ quên.
struct NetGuard {
  bool ok = netInit();

  NetGuard() = default;
  ~NetGuard() {
    if (ok)
      netCleanup();
  }

  NetGuard(const NetGuard &) = delete;
  NetGuard &operator=(const NetGuard &) = delete;
};
