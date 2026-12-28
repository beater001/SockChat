#include "protocol/discovery/DiscoveryService.hpp"
#include "net/SockAddr.hpp"
#include "platform/NetPlatform.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <algorithm>
#include <array>
#include <exception>
#include <functional>
#include <mutex>
#include <random>
#include <thread>
namespace {
constexpr std::size_t kMaxTrackedPeers = 512;

std::string sanitizePeerName(const std::string &raw) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    const auto ch = static_cast<unsigned char>(raw[i]);
    // Strip 8-bit UTF-8 C1 CSI (0xC2 0x9B)
    if (ch == 0xC2 && i + 1 < raw.size() &&
        static_cast<unsigned char>(raw[i + 1]) == 0x9B) {
      ++i;
      continue;
    }
    if (ch < 32 || ch == 127)
      continue;
    out.push_back(static_cast<char>(ch));
    if (out.size() >= DISCOVERY_NAME_SIZE)
      break;
  }
  // Ensure we don't split a UTF-8 sequence when hitting DISCOVERY_NAME_SIZE
  if (out.size() == DISCOVERY_NAME_SIZE && raw.size() > DISCOVERY_NAME_SIZE) {
    std::size_t end = out.size();
    while (end > 0 &&
           (static_cast<unsigned char>(out[end - 1]) & 0xC0u) == 0x80u) {
      --end;
    }
    if (end > 0 &&
        (static_cast<unsigned char>(out[end - 1]) & 0xC0u) == 0xC0u) {
      const unsigned char lead = static_cast<unsigned char>(out[end - 1]);
      std::size_t need = 1;
      if ((lead & 0xE0u) == 0xC0u)
        need = 2;
      else if ((lead & 0xF0u) == 0xE0u)
        need = 3;
      else if ((lead & 0xF8u) == 0xF0u)
        need = 4;
      if (out.size() - (end - 1) < need) {
        out.resize(end - 1);
      }
    }
  }
  return out.empty() ? "Anonymous" : out;
}

template <typename Fn, typename Arg>
void invokeSafe(const Fn &fn, const Arg &arg) noexcept {
  if (!fn)
    return;
  try {
    fn(arg);
  } catch (...) {
  }
}

bool sendFromInterface(const std::string &localIp, const SockAddr &dest,
                       const std::uint8_t *data, std::size_t size,
                       int &outErr) {
  UdpSocket nicSock;
  if (!nicSock.openSocket(AF_INET)) {
    outErr = nicSock.lastError();
    return false;
  }
  if (!nicSock.setBroadcast(true)) {
    outErr = nicSock.lastError();
    return false;
  }
  SockAddr bindLocal(localIp, 0, AF_INET);
  if (!bindLocal.isValid() || !nicSock.bindAddr(bindLocal)) {
    outErr = nicSock.lastError();
    return false;
  }
  if (nicSock.sendTo(dest, data, size) == SOCK_ERROR) {
    outErr = nicSock.lastError();
    return false;
  }
  outErr = 0;
  return true;
}
} // namespace
DiscoveryService::DiscoveryService(DiscoveryConfig config)
    : config_(std::move(config)) {
  if (config_.localName.empty())
    config_.localName = "Anonymous";
  if (config_.announceIntervalSec <= 0)
    config_.announceIntervalSec = 1;
  if (config_.peerTimeoutSec <= 0)
    config_.peerTimeoutSec = 1;
  if (config_.peerTimeoutSec <= config_.announceIntervalSec)
    config_.peerTimeoutSec = config_.announceIntervalSec + 1;
  localPeerId_ = generatePeerId();
}
DiscoveryService::~DiscoveryService() { stop(); }

std::uint32_t DiscoveryService::generatePeerId() {
  std::random_device rd;
  const auto nowTick = static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  const std::uint32_t pid = netCurrentProcessId();
  const auto tidHash = static_cast<std::uint64_t>(
      std::hash<std::thread::id>{}(std::this_thread::get_id()));
  std::seed_seq seed{rd(),
                     rd(),
                     pid,
                     static_cast<std::uint32_t>(nowTick),
                     static_cast<std::uint32_t>(nowTick >> 32),
                     static_cast<std::uint32_t>(tidHash),
                     static_cast<std::uint32_t>(tidHash >> 32)};
  std::mt19937 rng(seed);
  std::uniform_int_distribution<std::uint32_t> dist(1u, 0xFFFFFFFFu);
  return dist(rng);
}

bool DiscoveryService::start() {
  std::lock_guard<std::mutex> lock(lifecycleMutex_);
  return startLocked();
}

bool DiscoveryService::startLocked() {
  if (running_.load()) {
    return true;
  }
  if (listenThread_.joinable() || maintenanceThread_.joinable()) {
    stopLocked();
  }
  broadcastAddr_ = SockAddr(config_.broadcastIp, config_.udpPort, AF_INET);
  if (!broadcastAddr_.isValid()) {
    reportError("Invalid broadcast IP: " + config_.broadcastIp);
    return false;
  }
  if (!listenSock_.createListener(config_.udpPort)) {
    const int err = listenSock_.lastError();
    listenSock_.closeSocket();
    reportError("Failed to bind UDP discovery port " +
                std::to_string(config_.udpPort) +
                " (err=" + std::to_string(err) + ")");
    return false;
  }
  if (!listenSock_.setRecvTimeoutMs(500)) {
    const int err = listenSock_.lastError();
    listenSock_.closeSocket();
    reportError("Failed to set UDP recv timeout (err=" + std::to_string(err) +
                ")");
    return false;
  }
  if (!sendSock_.openSocket(AF_INET) || !sendSock_.setBroadcast(true)) {
    const int err = sendSock_.lastError();
    sendSock_.closeSocket();
    listenSock_.closeSocket();
    reportError("Failed to configure UDP broadcast socket (err=" +
                std::to_string(err) + ")");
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
  try {
    listenThread_ = std::thread(&DiscoveryService::listenLoop, this);
    maintenanceThread_ = std::thread(&DiscoveryService::maintenanceLoop, this);
  } catch (const std::exception &) {
    stopLocked();
    reportError("Failed to start discovery worker threads");
    return false;
  }
  sendPresence(localStatus_.load());
  return true;
}

void DiscoveryService::stop() {
  std::lock_guard<std::mutex> lock(lifecycleMutex_);
  stopLocked();
}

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

void DiscoveryService::setStatus(PeerStatus status) {
  if (status != PeerStatus::Online && status != PeerStatus::Away)
    return;
  localStatus_.store(status);
  if (running_.load()) {
    sendPresence(status);
  }
}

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

bool DiscoveryService::sendPresence(PeerStatus status) {
  bool sent = false;
  int lastErr = 0;
  {
    std::lock_guard<std::mutex> lock(sendMutex_);
    if (!sendSock_.isValid())
      return false;
    const PeerStatus effectiveStatus =
        (status == PeerStatus::Offline) ? PeerStatus::Offline
                                        : localStatus_.load();
    if (effectiveStatus != PeerStatus::Offline && !running_.load())
      return false;

    DiscoveryPacket pkt;
    pkt.name = config_.localName;
    pkt.tcpPort = config_.localTcpPort;
    pkt.status = effectiveStatus;
    pkt.peerId = localPeerId_;
    std::vector<std::uint8_t> bytes;
    if (!pkt.serializeTo(bytes)) {
      lastErr = -1;
    } else if (config_.broadcastIp == "255.255.255.255") {
      // Enumerate all active IPv4 interfaces so multi-homed Windows/Linux
      // hosts (Wi-Fi + Ethernet, VPN, WSL, Hyper-V, VMware, VirtualBox)
      // broadcast on every LAN subnet instead of only the default route NIC.
      const auto nicTargets = netGetIpv4Broadcasts();
      for (const auto &nic : nicTargets) {
        SockAddr subnetBcast(nic.broadcastIp, config_.udpPort, AF_INET);
        if (!subnetBcast.isValid())
          continue;
        int nicErr = 0;
        if (sendFromInterface(nic.localIp, subnetBcast, bytes.data(),
                              bytes.size(), nicErr)) {
          sent = true;
        } else if (sendSock_.sendTo(subnetBcast, bytes.data(), bytes.size()) !=
                   SOCK_ERROR) {
          sent = true;
        } else {
          lastErr = (nicErr != 0) ? nicErr : sendSock_.lastError();
        }
#ifdef _WIN32
        // Also emit limited broadcast bound to this NIC so peers relying on
        // 255.255.255.255 still receive it under Windows strong host model.
        int limitedErr = 0;
        if (sendFromInterface(nic.localIp, broadcastAddr_, bytes.data(),
                              bytes.size(), limitedErr)) {
          sent = true;
        }
#endif
      }

      if (sendSock_.sendTo(broadcastAddr_, bytes.data(), bytes.size()) !=
          SOCK_ERROR) {
        sent = true;
      } else if (lastErr == 0) {
        lastErr = sendSock_.lastError();
      }

      if (!sent || nicTargets.empty()) {
        SockAddr loBcast("127.255.255.255", config_.udpPort, AF_INET);
        if (sendSock_.sendTo(loBcast, bytes.data(), bytes.size()) !=
            SOCK_ERROR) {
          sent = true;
        } else if (lastErr == 0) {
          lastErr = sendSock_.lastError();
        }
      }
    } else {
      if (sendSock_.sendTo(broadcastAddr_, bytes.data(), bytes.size()) !=
          SOCK_ERROR) {
        sent = true;
      } else {
        lastErr = sendSock_.lastError();
      }
    }
  }
  if (!sent && status != PeerStatus::Offline) {
    if (lastErr < 0) {
      reportError("Failed to serialize DiscoveryPacket");
    } else {
      reportError("UDP broadcast send failed (err=" + std::to_string(lastErr) +
                  ")");
    }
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

void DiscoveryService::listenLoop() {
  std::array<std::uint8_t, 2048> buf{};
  int consecutiveErrors = 0;
  auto lastErrReport = std::chrono::steady_clock::time_point{};
  while (running_.load()) {
    SockAddr sender;
    const NetResult n = listenSock_.recvFrom(sender, buf.data(), buf.size());
    if (n > 0) {
      consecutiveErrors = 0;
      handleIncomingPacket(sender, buf.data(), static_cast<std::size_t>(n));
      continue;
    }
    if (!running_.load())
      break;
    const int err = listenSock_.lastError();
    if (n == SOCK_ERROR && !netIsTimedOut(err)) {
      ++consecutiveErrors;
      const auto now = std::chrono::steady_clock::now();
      if (consecutiveErrors == 1 ||
          now - lastErrReport >= std::chrono::seconds(5)) {
        lastErrReport = now;
        reportError("UDP discovery recv failed (err=" + std::to_string(err) +
                    ")");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    } else {
      consecutiveErrors = 0;
    }
  }
}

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

void DiscoveryService::upsertPeer(const PeerInfo &info) {
  bool isNew = false;
  bool statusChanged = false;
  std::lock_guard<std::mutex> dispatchLock(callbackDispatchMutex_);
  {
    std::lock_guard<std::mutex> lock(peersMutex_);
    auto it = peers_.find(info.peerId);
    if (it == peers_.end()) {
      if (peers_.size() >= kMaxTrackedPeers) {
        return;
      }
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

void DiscoveryService::removePeer(std::uint32_t peerId) {
  PeerInfo removed;
  bool found = false;
  std::lock_guard<std::mutex> dispatchLock(callbackDispatchMutex_);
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
void DiscoveryService::cleanupExpiredPeers() {
  std::vector<PeerInfo> expired;
  const auto now = std::chrono::steady_clock::now();
  const auto timeout = std::chrono::seconds(config_.peerTimeoutSec);
  std::lock_guard<std::mutex> dispatchLock(callbackDispatchMutex_);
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
