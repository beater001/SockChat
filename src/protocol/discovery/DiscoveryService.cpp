#include "protocol/discovery/DiscoveryService.hpp"
#include "net/SockAddr.hpp"
#include "platform/NetPlatform.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include <algorithm>
#include <array>
#include <mutex>
#include <random>
#include <thread>
namespace {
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
    return false;
  }
  if (!listenSock_.createListener(config_.udpPort)) {
    listenSock_.closeSocket();
    return false;
  }
  if (!listenSock_.setRecvTimeoutMs(500)) {
    listenSock_.closeSocket();
    return false;
  }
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
  sendPresence(localStatus_.load());
  listenThread_ = std::thread(&DiscoveryService::listenLoop, this);
  maintenanceThread_ = std::thread(&DiscoveryService::maintenanceLoop, this);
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


bool DiscoveryService::isRunning() const noexcept{
  return running_.load();
}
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
