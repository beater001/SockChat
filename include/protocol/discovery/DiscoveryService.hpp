#pragma once
#include "net/SockAddr.hpp"
#include "net/UdpSocket.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <functional>

// Thông tin của 1 máy (peer) lưu trong Sổ điểm danh
struct PeerInfo
{
  std::uint32_t peerId = 0;
  std::string name;
  std::string ip; // IP nguồn lấy từ recvFrom()
  std::uint16_t tcpPort = 0;
  PeerStatus status = PeerStatus::Online;
  std::chrono::steady_clock::time_point lastSeen; // Đồng hồ bấm giờ để tính quá hạn 10s
};

// Cấu hình khi khởi chạy UDP Discovery
struct DiscoveryConfig
{
  std::string localName = "Anonymous";
  std::uint16_t localTcpPort = 0;
  std::uint16_t udpPort = DEFAULT_DISCOVERY_PORT; // 45454
  std::string broadcastIp = "255.255.255.255";
  int announceIntervalSec = 3; // Gửi broadcast mỗi 3s
  int peerTimeoutSec = 10;     // Xóa sau 10s không có tín hiệu
};

// Callbacks are invoked on DiscoveryService background worker threads without
// holding internal locks. Implementations must not call start(), stop(), or
// destroy this DiscoveryService from inside a callback, and should not throw
// (any thrown exceptions are caught and ignored).
struct DiscoveryCallbacks
{
  std::function<void(const PeerInfo &)> onPeerOnline;
  std::function<void(const PeerInfo &)> onPeerOffline;
  std::function<void(const PeerInfo &)> onPeerStatusChanged;
  std::function<void(const std::string &)> onError;
};

class DiscoveryService
{
private:
  bool startLocked();
  void stopLocked();

  // 2 luồng chạy song song
  void listenLoop();      // Nghe UDP liên tục (timeout 500ms)
  void maintenanceLoop(); // Gửi announce 3s/lần + dọn peer quá hạn 10s

  // Xử lý gói tin
  bool sendPresence(PeerStatus status);
  void handleIncomingPacket(const SockAddr &sender, const std::uint8_t *data,
                            std::size_t len);
  void reportError(const std::string &msg);

  // Thao tác trên Sổ điểm danh (đều khóa bằng peersMutex_)
  void upsertPeer(const PeerInfo &info);
  void removePeer(std::uint32_t peerId);
  void cleanupExpiredPeers();

  static std::uint32_t generatePeerId();

  DiscoveryConfig config_;
  std::uint32_t localPeerId_ = 0;

  UdpSocket listenSock_;
  UdpSocket sendSock_;
  SockAddr broadcastAddr_;

  mutable std::mutex lifecycleMutex_;
  std::atomic<bool> running_{false};
  std::thread listenThread_;
  std::thread maintenanceThread_;

  // Chuông đánh thức sớm luồng maintenance khi stop()
  std::mutex cvMutex_;
  std::condition_variable cv_;

  // Sổ điểm danh các peer online
  mutable std::mutex peersMutex_;
  std::unordered_map<std::uint32_t, PeerInfo> peers_;

  std::atomic<PeerStatus> localStatus_{PeerStatus::Online};
  mutable std::mutex sendMutex_;
  mutable std::mutex callbacksMutex_;
  mutable std::mutex callbackDispatchMutex_;
  DiscoveryCallbacks callbacks_;

public:
  explicit DiscoveryService(DiscoveryConfig config);
  ~DiscoveryService();

  // Không cho copy (vì quản lý socket và thread)
  DiscoveryService(const DiscoveryService &) = delete;
  DiscoveryService &operator=(const DiscoveryService &) = delete;

  // API công khai cho tầng CLI / TCP gọi
  // start() and stop() are thread-safe and serialized via lifecycleMutex_.
  // stop() clears the tracked peer table after worker threads join.
  bool start();
  void stop();
  bool isRunning() const noexcept;

  std::uint32_t localPeerId() const noexcept;
  // Returns all currently known active peers (including PeerStatus::Away),
  // sorted deterministically by (name, peerId).
  std::vector<PeerInfo> getOnlinePeers() const;

  void setCallbacks(DiscoveryCallbacks callbacks);
  void setStatus(PeerStatus status); // Dùng cho lệnh /status <online|away> (chỉ nhận Online/Away, gửi broadcast ngay)
  PeerStatus localStatus() const noexcept;

};
