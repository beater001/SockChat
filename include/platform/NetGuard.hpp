#pragma once
#include "platform/NetPlatform.hpp"

// RAII guard for global network initialization/cleanup (required by Winsock).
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
