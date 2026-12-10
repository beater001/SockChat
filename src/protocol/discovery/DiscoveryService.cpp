#include "protocol/discovery/DiscoveryService.hpp"
#include "net/SockAddr.hpp"
#include "platform/NetPlatform.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <algorithm>
#include <array>
#include <mutex>
#include <random>
#include <thread>

// ============================================================================
// DiscoveryService — Dịch vụ tự động tìm kiếm máy ngang hàng trên LAN (UDP)
// ============================================================================
// Kiến trúc đa luồng của DiscoveryService (cực dễ giải thích khi vấn đáp):
// - Dùng 2 socket UDP tách biệt:
//   + listenSock_: gắn vào cổng 45454 (có timeout đọc 500ms) để đón gói broadcast.
//   + sendSock_  : bật cờ SO_BROADCAST để phát loa ra địa chỉ 255.255.255.255:45454.
// - Dùng 2 luồng nền chạy song song:
//   1. listenLoop()     : Liên tục nghe UDP, lọc gói rác/gói của chính mình, cập nhật Sổ điểm danh.
//   2. maintenanceLoop(): Ngủ bằng condition_variable (500ms/nhịp), cứ đủ 3 giây thì phát loa
//                         Online/Away 1 lần, đồng thời quét xóa những máy đã im lặng quá 10 giây.
// - Quy tắc chống Deadlock: Mọi callback báo ra UI (onPeerOnline/Offline/StatusChanged)
//   LUÔN được gọi BÊN NGOÀI khóa `peersMutex_`.

namespace {

// Lọc bỏ các ký tự điều khiển (< 32 hoặc 127) khỏi tên peer nhận từ mạng để tránh phá giao diện console.
std::string sanitizePeerName(const std::string &raw) {
  std::string out;
  out.reserve(raw.size());
  for (char rawCh : raw) {
    const auto ch = static_cast<unsigned char>(rawCh);
    if (ch < 32 || ch == 127)
      continue;
    out.push_back(static_cast<char>(ch));
    if (out.size() >= DISCOVERY_NAME_SIZE)
      break;
  }
  return out.empty() ? "Anonymous" : out;
}

// Gọi hàm callback an toàn (bọc try-catch để nếu code bên ngoài ném ngoại lệ cũng không làm sập luồng mạng).
template <typename Fn, typename Arg>
void invokeSafe(const Fn &fn, const Arg &arg) noexcept {
  if (!fn)
    return;
  try {
    fn(arg);
  } catch (...) {
  }
}

} // namespace

// Khởi tạo cấu hình mặc định an toàn và sinh ngay mã định danh ngẫu nhiên `localPeerId_`.
DiscoveryService::DiscoveryService(DiscoveryConfig config)
    : config_(std::move(config)) {
  if (config_.localName.empty())
    config_.localName = "Anonymous";
  if (config_.announceIntervalSec <= 0)
    config_.announceIntervalSec = 1;
  if (config_.peerTimeoutSec <= 0)
    config_.peerTimeoutSec = 1;
  localPeerId_ = generatePeerId();
}

DiscoveryService::~DiscoveryService() { stop(); }

// Sinh mã PeerId 32-bit ngẫu nhiên (khác 0) kết hợp phần cứng random_device và đồng hồ nano-giây,
// giúp mở nhiều cửa sổ trên cùng 1 máy vào cùng 1 thời điểm vẫn không bao giờ bị trùng ID.
std::uint32_t DiscoveryService::generatePeerId() {
  std::random_device rd;
  const auto nowTick = static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  std::seed_seq seed{rd(), rd(), static_cast<std::uint32_t>(nowTick),
                     static_cast<std::uint32_t>(nowTick >> 32)};
  std::mt19937 rng(seed);
  std::uniform_int_distribution<std::uint32_t> dist(1u, 0xFFFFFFFFu);
  return dist(rng);
}

// Khởi động dịch vụ (khóa lifecycleMutex_ để an toàn nếu có 2 luồng cùng gọi start/stop).
bool DiscoveryService::start() {
  std::lock_guard<std::mutex> lock(lifecycleMutex_);
  return startLocked();
}

// Quy trình mở socket, phát gói chào sân đầu tiên và bật 2 luồng nền.
bool DiscoveryService::startLocked() {
  if (running_.load()) {
    return true;
  }
  if (listenThread_.joinable() || maintenanceThread_.joinable()) {
    stopLocked();
  }
  broadcastAddr_ = SockAddr(config_.broadcastIp, config_.udpPort, AF_INET);
  if (!broadcastAddr_.isValid()) {
    return false;
  }
  // Mở cổng nghe UDP (0.0.0.0:udpPort) kèm timeout 500ms để luồng nghe không bị treo cứng khi tắt app
  if (!listenSock_.createListener(config_.udpPort)) {
    listenSock_.closeSocket();
    return false;
  }
  if (!listenSock_.setRecvTimeoutMs(500)) {
    listenSock_.closeSocket();
    return false;
  }
  // Mở socket gửi UDP và xin quyền phát quảng bá (SO_BROADCAST)
  if (!sendSock_.openSocket(AF_INET) || !sendSock_.setBroadcast(true)) {
    sendSock_.closeSocket();
    listenSock_.closeSocket();
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    peers_.clear();
  }
  if (localPeerId_ == 0) {
    localPeerId_ = generatePeerId();
  }
  running_.store(true);
  // Phát ngay 1 gói chào sân đầu tiên để các máy trong LAN thấy mình tức thì không cần đợi 3 giây
  sendPresence(localStatus_.load());
  listenThread_ = std::thread(&DiscoveryService::listenLoop, this);
  maintenanceThread_ = std::thread(&DiscoveryService::maintenanceLoop, this);
  return true;
}

void DiscoveryService::stop() {
  std::lock_guard<std::mutex> lock(lifecycleMutex_);
  stopLocked();
}

// Quy trình dừng sạch:
// 1. Hạ cờ running_ = false và phát ngay 1 gói Offline để các máy khác gạch tên mình tức thì.
// 2. Bấm chuông cv_.notify_all() đánh thức luồng maintenance dậy ngay lập tức (không phải chờ ngủ hết 3s).
// 3. Chờ (join) cả 2 luồng kết thúc, đóng các socket và xóa Sổ điểm danh.
void DiscoveryService::stopLocked() {
  const bool wasRunning = running_.exchange(false);
  if (wasRunning) {
    sendPresence(PeerStatus::Offline);
  }
  cv_.notify_all();
  if (maintenanceThread_.joinable()) {
    maintenanceThread_.join();
  }
  if (listenThread_.joinable()) {
    listenThread_.join();
  }
  {
    std::lock_guard<std::mutex> lock(sendMutex_);
    sendSock_.closeSocket();
  }
  listenSock_.closeSocket();
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    peers_.clear();
  }
}

bool DiscoveryService::isRunning() const noexcept { return running_.load(); }

std::uint32_t DiscoveryService::localPeerId() const noexcept {
  return localPeerId_;
}

PeerStatus DiscoveryService::localStatus() const noexcept {
  return localStatus_.load();
}

void DiscoveryService::setCallbacks(DiscoveryCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  callbacks_ = std::move(callbacks);
}

// Xử lý khi người dùng gõ /status <online|away>: lưu trạng thái mới và phát loa cập nhật ngay lập tức.
void DiscoveryService::setStatus(PeerStatus status) {
  if (status != PeerStatus::Online && status != PeerStatus::Away)
    return;
  localStatus_.store(status);
  if (running_.load()) {
    sendPresence(status);
  }
}

// Lấy danh sách bản sao các peer đang hoạt động (đã sắp xếp cố định theo Tên -> PeerId
// để lệnh /list luôn đánh số thứ tự ổn định 1, 2, 3...).
std::vector<PeerInfo> DiscoveryService::getOnlinePeers() const {
  std::vector<PeerInfo> list;
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    list.reserve(peers_.size());
    for (const auto &kv : peers_) {
      list.push_back(kv.second);
    }
  }
  std::sort(list.begin(), list.end(), [](const PeerInfo &a, const PeerInfo &b) {
    if (a.name != b.name)
      return a.name < b.name;
    return a.peerId < b.peerId;
  });
  return list;
}

// Đóng gói DiscoveryPacket và bắn ra địa chỉ UDP Broadcast.
// (Có fallback sang 127.255.255.255 nếu máy đang tắt sạch Wi-Fi/dây mạng khiến 255.255.255.255 không có route).
bool DiscoveryService::sendPresence(PeerStatus status) {
  DiscoveryPacket pkt;
  pkt.name = config_.localName;
  pkt.tcpPort = config_.localTcpPort;
  pkt.status = status;
  pkt.peerId = localPeerId_;
  std::vector<std::uint8_t> bytes;
  if (!pkt.serializeTo(bytes)) {
    reportError("Failed to serialize DiscoveryPacket");
    return false;
  }
  bool sent = false;
  int lastErr = 0;
  {
    std::lock_guard<std::mutex> lock(sendMutex_);
    if (!sendSock_.isValid())
      return false;
    if (status != PeerStatus::Offline && !running_.load())
      return false;
    if (sendSock_.sendTo(broadcastAddr_, bytes.data(), bytes.size()) !=
        SOCK_ERROR) {
      sent = true;
    } else if (config_.broadcastIp == "255.255.255.255") {
      SockAddr loBcast("127.255.255.255", config_.udpPort, AF_INET);
      if (sendSock_.sendTo(loBcast, bytes.data(), bytes.size()) != SOCK_ERROR) {
        sent = true;
      } else {
        lastErr = sendSock_.lastError();
      }
    } else {
      lastErr = sendSock_.lastError();
    }
  }
  if (!sent && status != PeerStatus::Offline) {
    reportError("UDP broadcast send failed (err=" + std::to_string(lastErr) +
                ")");
  }
  return sent;
}

void DiscoveryService::reportError(const std::string &msg) {
  std::function<void(const std::string &)> errCb;
  {
    std::lock_guard<std::mutex> lock(callbacksMutex_);
    errCb = callbacks_.onError;
  }
  invokeSafe(errCb, msg);
}

// Luồng nền 1: Liên tục hứng các gói UDP gửi tới cổng 45454.
void DiscoveryService::listenLoop() {
  std::array<std::uint8_t, 2048> buf{};
  while (running_.load()) {
    SockAddr sender;
    const NetResult n = listenSock_.recvFrom(sender, buf.data(), buf.size());
    if (n > 0) {
      handleIncomingPacket(sender, buf.data(), static_cast<std::size_t>(n));
      continue;
    }
    if (!running_.load())
      break;
    if (n == SOCK_ERROR && !netIsTimedOut(listenSock_.lastError())) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
}

// Luồng nền 2: Phát loa định kỳ mỗi 3 giây và quét dọn các peer mất tín hiệu quá 10 giây.
void DiscoveryService::maintenanceLoop() {
  auto lastAnnounce = std::chrono::steady_clock::now();
  while (running_.load()) {
    {
      std::unique_lock<std::mutex> lock(cvMutex_);
      cv_.wait_for(lock, std::chrono::milliseconds(500),
                   [this]() { return !running_.load(); });
    }
    if (!running_.load())
      break;
    const auto now = std::chrono::steady_clock::now();
    if (now - lastAnnounce >=
        std::chrono::seconds(config_.announceIntervalSec)) {
      sendPresence(localStatus_.load());
      lastAnnounce = now;
    }
    cleanupExpiredPeers();
  }
}

// Kiểm tra nghiêm ngặt gói UDP nhận được:
// 1. Đúng Header 8 byte ('S','C', Version 1, Type == Discovery).
// 2. Độ dài byte còn lại khớp đúng payloadLength (không thừa byte rác).
// 3. Bỏ qua gói có peerId == 0 hoặc peerId trùng với chính mình (vì broadcast tự dội lại máy mình!).
// 4. Nếu là gói Offline -> xóa ngay; nếu Online/Away -> thêm hoặc cập nhật Sổ điểm danh.
void DiscoveryService::handleIncomingPacket(const SockAddr &sender,
                                            const std::uint8_t *data,
                                            std::size_t len) {
  ByteRead in(data, len);
  PacketHeader header;
  if (!Packet::decodeHeader(in, header))
    return;
  if (header.type != PacketType::Discovery)
    return;
  if (in.remaining() != header.payloadLength)
    return;
  DiscoveryPacket pkt;
  if (!pkt.decodePayload(in) || in.remaining() != 0)
    return;
  if (pkt.peerId == 0 || pkt.peerId == localPeerId_)
    return;
  if (pkt.status == PeerStatus::Offline) {
    removePeer(pkt.peerId);
    return;
  }
  PeerInfo info;
  info.peerId = pkt.peerId;
  info.name = sanitizePeerName(pkt.name);
  info.ip = sender.getIp();
  info.tcpPort = pkt.tcpPort;
  info.status = pkt.status;
  info.lastSeen = std::chrono::steady_clock::now();
  upsertPeer(info);
}

// Thêm mới hoặc gia hạn đồng hồ `lastSeen` cho 1 peer trong Sổ điểm danh.
// Chỉ kích hoạt callback khi có người MỚI xuất hiện (onPeerOnline) hoặc ĐỔI trạng thái (onPeerStatusChanged).
void DiscoveryService::upsertPeer(const PeerInfo &info) {
  bool isNew = false;
  bool statusChanged = false;
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    auto it = peers_.find(info.peerId);
    if (it == peers_.end()) {
      peers_.emplace(info.peerId, info);
      isNew = true;
    } else {
      statusChanged = (it->second.status != info.status);
      it->second = info;
    }
  }
  if (!isNew && !statusChanged)
    return;
  DiscoveryCallbacks cbCopy;
  {
    std::lock_guard<std::mutex> lock(callbacksMutex_);
    cbCopy = callbacks_;
  }
  if (isNew)
    invokeSafe(cbCopy.onPeerOnline, info);
  else if (statusChanged)
    invokeSafe(cbCopy.onPeerStatusChanged, info);
}

// Xóa tức thì 1 peer khi nhận được gói tin báo Offline từ họ.
void DiscoveryService::removePeer(std::uint32_t peerId) {
  PeerInfo removed;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    auto it = peers_.find(peerId);
    if (it != peers_.end()) {
      removed = it->second;
      removed.status = PeerStatus::Offline;
      peers_.erase(it);
      found = true;
    }
  }
  if (!found)
    return;
  DiscoveryCallbacks cbCopy;
  {
    std::lock_guard<std::mutex> lock(callbacksMutex_);
    cbCopy = callbacks_;
  }
  invokeSafe(cbCopy.onPeerOffline, removed);
}

// Quét toàn bộ Sổ điểm danh: ai quá `peerTimeoutSec` (10 giây) không gửi gói mới
// sẽ bị coi là rớt mạng -> xóa khỏi bảng và bắn sự kiện onPeerOffline.
void DiscoveryService::cleanupExpiredPeers() {
  std::vector<PeerInfo> expired;
  const auto now = std::chrono::steady_clock::now();
  const auto timeout = std::chrono::seconds(config_.peerTimeoutSec);
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    for (auto it = peers_.begin(); it != peers_.end();) {
      if (now - it->second.lastSeen >= timeout) {
        PeerInfo info = it->second;
        info.status = PeerStatus::Offline;
        expired.push_back(std::move(info));
        it = peers_.erase(it);
      } else {
        ++it;
      }
    }
  }
  if (expired.empty())
    return;
  DiscoveryCallbacks cbCopy;
  {
    std::lock_guard<std::mutex> lock(callbacksMutex_);
    cbCopy = callbacks_;
  }
  if (cbCopy.onPeerOffline) {
    for (const auto &peer : expired)
      invokeSafe(cbCopy.onPeerOffline, peer);
  }
}
