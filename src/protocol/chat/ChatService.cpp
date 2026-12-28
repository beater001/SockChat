#include "protocol/chat/ChatService.hpp"
#include "protocol/TcpPacketIO.hpp"

#include <algorithm>
#include <exception>
#include <utility>
#include <vector>

namespace {
constexpr std::size_t kMaxChatSessions = 256;

void pruneInactiveSessions(
    std::unordered_map<std::uint32_t, std::shared_ptr<ChatSession>> &sessions,
    std::uint32_t currentPartnerId) {
  if (sessions.size() < kMaxChatSessions) {
    return;
  }
  for (auto it = sessions.begin();
       it != sessions.end() && sessions.size() >= kMaxChatSessions;) {
    const auto &s = it->second;
    const bool active = s && s->activeSock && s->activeSock->isValid();
    if (it->first != currentPartnerId && !active) {
      it = sessions.erase(it);
    } else {
      ++it;
    }
  }
}

void invokePartnerEventSafe(
    const std::function<void(std::uint32_t, const std::string &,
                             const std::string &, bool)> &cb,
    std::uint32_t peerId, const std::string &peerName,
    const std::string &notice, bool clearedCurrent) noexcept {
  if (!cb) {
    return;
  }
  try {
    cb(peerId, peerName, notice, clearedCurrent);
  } catch (...) {
  }
}

void invokeMessageSafe(
    const std::function<void(std::uint32_t, const std::string &,
                             const std::string &, bool, std::size_t)> &cb,
    std::uint32_t peerId, const std::string &peerName, const std::string &text,
    bool isCurrent, std::size_t unread) noexcept {
  if (!cb) {
    return;
  }
  try {
    cb(peerId, peerName, text, isCurrent, unread);
  } catch (...) {
  }
}
} // namespace

ChatService::ChatService(ChatConfig config) : config_(std::move(config)) {}

ChatService::~ChatService() { stop(); }

void ChatService::setCallbacks(ChatCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  callbacks_ = std::move(callbacks);
}

ChatOpenResult ChatService::openChat(const PeerInfo &peer) {
  ChatOpenResult res;
  if (!running_.load()) {
    res.ok = false;
    res.errorMessage = "ChatService is shutting down.";
    return res;
  }
  if (peer.peerId == 0 || peer.ip.empty() || peer.tcpPort == 0) {
    res.ok = false;
    res.errorMessage = "Invalid peer info (missing peerId, ip, or tcpPort).";
    return res;
  }
  if (config_.localPeerId != 0 && peer.peerId == config_.localPeerId) {
    res.ok = false;
    res.errorMessage = "Cannot open chat with self.";
    return res;
  }

  bool hasValidSocket = false;
  bool reusedConnection = false;
  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    auto it = sessions_.find(peer.peerId);
    if (it != sessions_.end() && it->second->activeSock &&
        it->second->activeSock->isValid()) {
      hasValidSocket = true;
      reusedConnection = true;
      it->second->ip = peer.ip;
      it->second->tcpPort = peer.tcpPort;
      if (!peer.name.empty()) {
        it->second->name = sanitizeChatText(peer.name);
      }
    }
  }

  if (!hasValidSocket) {
    auto sock = std::make_shared<TcpSocket>();
    const SockAddr targetAddr(peer.ip, peer.tcpPort, AF_INET);
    if (!targetAddr.isValid() ||
        !sock->connectTo(targetAddr, config_.handshakeTimeoutMs)) {
      sock->closeSocket();
      res.ok = false;
      res.errorMessage = "Failed to connect to peer.";
      return res;
    }
    sock->setNoDelay(true);
    if (config_.handshakeTimeoutMs > 0) {
      sock->setSendTimeoutMs(config_.handshakeTimeoutMs);
    }

    ChatHelloPacket hello;
    hello.peerId = config_.localPeerId;
    hello.tcpPort = config_.localTcpPort;
    hello.name = config_.localName;
    if (!sendPacket(*sock, hello)) {
      sock->shutdownSocket();
      sock->closeSocket();
      res.ok = false;
      res.errorMessage = "Failed to send ChatHelloPacket.";
      return res;
    }

    PacketHeader header;
    std::vector<std::uint8_t> payload;
    auto status =
        recvPacket(*sock, header, payload, running_, config_.handshakeTimeoutMs);
    if (status != RecvPacketStatus::Ok ||
        header.type != PacketType::ChatHelloAck) {
      sock->shutdownSocket();
      sock->closeSocket();
      res.ok = false;
      res.errorMessage = "Timed out or failed waiting for ChatHelloAck.";
      return res;
    }

    ByteRead in(payload);
    ChatHelloAckPacket ack;
    if (!ack.decodePayload(in) || in.remaining() != 0) {
      sock->shutdownSocket();
      sock->closeSocket();
      res.ok = false;
      res.errorMessage = "Received malformed ChatHelloAckPacket.";
      return res;
    }
    if (ack.peerId != peer.peerId) {
      sock->shutdownSocket();
      sock->closeSocket();
      res.ok = false;
      res.errorMessage = "Peer ID mismatch during chat handshake.";
      return res;
    }

    std::string resolvedName =
        sanitizeChatText(!ack.name.empty() ? ack.name : peer.name);
    if (resolvedName.empty()) {
      resolvedName = "Peer#" + std::to_string(peer.peerId);
    }

    bool shouldSpawnWorker = false;
    std::shared_ptr<TcpSocket> replacedSock;
    std::shared_ptr<ChatSession> sessionPtr;
    {
      std::lock_guard<std::mutex> lock(sessionsMutex_);
      if (!running_.load()) {
        sock->shutdownSocket();
        sock->closeSocket();
        res.ok = false;
        res.errorMessage = "ChatService is shutting down.";
        return res;
      }
      auto it = sessions_.find(peer.peerId);
      if (it == sessions_.end()) {
        pruneInactiveSessions(sessions_, currentPartnerId_);
        sessionPtr = std::make_shared<ChatSession>();
        sessionPtr->peerId = peer.peerId;
        sessions_.emplace(peer.peerId, sessionPtr);
      } else {
        sessionPtr = it->second;
      }
      sessionPtr->name = resolvedName;
      sessionPtr->ip = peer.ip;
      sessionPtr->tcpPort = ack.tcpPort != 0 ? ack.tcpPort : peer.tcpPort;

      if (sessionPtr->activeSock && sessionPtr->activeSock->isValid()) {
        // Deterministic simultaneous-connect tie-breaker:
        // connection initiated by the smaller peerId wins.
        if (config_.localPeerId < peer.peerId) {
          replacedSock = std::move(sessionPtr->activeSock);
          sessionPtr->activeSock = sock;
          shouldSpawnWorker = true;
        } else {
          sock->shutdownSocket();
          sock->closeSocket();
          reusedConnection = true;
        }
      } else {
        sessionPtr->activeSock = sock;
        shouldSpawnWorker = true;
      }
    }

    if (replacedSock) {
      // Only shutdown; the old receiver thread owns closeSocket().
      replacedSock->shutdownSocket();
    }

    if (shouldSpawnWorker) {
      reapFinishedWorkers();
      std::uint32_t targetId = peer.peerId;
      try {
        auto slot = std::make_shared<WorkerSlot>();
        std::lock_guard<std::mutex> lock(workersMutex_);
        if (!running_.load()) {
          {
            std::lock_guard<std::mutex> sLock(sessionsMutex_);
            if (sessionPtr->activeSock == sock) {
              sessionPtr->activeSock.reset();
            }
          }
          sock->shutdownSocket();
          sock->closeSocket();
          res.ok = false;
          res.errorMessage = "ChatService is shutting down.";
          return res;
        }
        slot->thread =
            std::thread([this, slot, sock, targetId, resolvedName]() {
              runConnectionLoop(sock, targetId, resolvedName);
              slot->done.store(true);
            });
        workers_.push_back(std::move(slot));
      } catch (const std::exception &) {
        {
          std::lock_guard<std::mutex> sLock(sessionsMutex_);
          if (sessionPtr->activeSock == sock) {
            sessionPtr->activeSock.reset();
          }
        }
        sock->shutdownSocket();
        sock->closeSocket();
        res.ok = false;
        res.errorMessage = "Failed to spawn chat receiver thread.";
        return res;
      }
    }
  }

  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    auto it = sessions_.find(peer.peerId);
    if (it == sessions_.end() || !it->second->activeSock ||
        !it->second->activeSock->isValid()) {
      res.ok = false;
      res.errorMessage = "Chat session closed before opening.";
      return res;
    }

    currentPartnerId_ = peer.peerId;
    res.reusedConnection = reusedConnection;
    res.peerId = peer.peerId;
    res.peerName = it->second->name;

    auto &history = it->second->history;
    std::size_t count = std::min(it->second->unreadCount, history.size());
    auto startIt = history.end() - static_cast<std::ptrdiff_t>(count);
    res.unreadMessages.assign(startIt, history.end());
    it->second->unreadCount = 0;
  }

  res.ok = true;
  res.errorMessage.clear();
  return res;
}

void ChatService::handleAcceptedChatConnection(std::shared_ptr<TcpSocket> sock,
                                               const std::string &remoteIp,
                                               const ChatHelloPacket &hello) {
  if (!sock || !sock->isValid() || hello.peerId == 0 || hello.tcpPort == 0 ||
      (config_.localPeerId != 0 && hello.peerId == config_.localPeerId) ||
      !running_.load()) {
    if (sock) {
      sock->shutdownSocket();
      sock->closeSocket();
    }
    return;
  }

  sock->setNoDelay(true);
  if (config_.handshakeTimeoutMs > 0) {
    sock->setSendTimeoutMs(config_.handshakeTimeoutMs);
  }

  // Send ChatHelloAck BEFORE mutating or replacing any existing healthy session.
  ChatHelloAckPacket ack;
  ack.peerId = config_.localPeerId;
  ack.tcpPort = config_.localTcpPort;
  ack.name = config_.localName;
  if (!sendPacket(*sock, ack)) {
    sock->shutdownSocket();
    sock->closeSocket();
    return;
  }

  std::string sanitizedName = sanitizeChatText(hello.name);
  if (sanitizedName.empty()) {
    sanitizedName = "Peer#" + std::to_string(hello.peerId);
  }

  std::shared_ptr<TcpSocket> oldSock;
  bool accepted = false;
  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    if (!running_.load()) {
      sock->shutdownSocket();
      sock->closeSocket();
      return;
    }
    auto it = sessions_.find(hello.peerId);
    std::shared_ptr<ChatSession> sessionPtr;
    if (it == sessions_.end()) {
      pruneInactiveSessions(sessions_, currentPartnerId_);
      sessionPtr = std::make_shared<ChatSession>();
      sessionPtr->peerId = hello.peerId;
      sessions_.emplace(hello.peerId, sessionPtr);
    } else {
      sessionPtr = it->second;
    }

    if (sessionPtr->activeSock && sessionPtr->activeSock->isValid() &&
        !(hello.peerId < config_.localPeerId)) {
      // Tie-breaker: our outgoing connection (smaller localPeerId) wins.
      accepted = false;
    } else {
      sessionPtr->name = sanitizedName;
      sessionPtr->ip = remoteIp;
      sessionPtr->tcpPort = hello.tcpPort;
      oldSock = std::move(sessionPtr->activeSock);
      sessionPtr->activeSock = sock;
      accepted = true;
    }
  }

  if (!accepted) {
    sock->shutdownSocket();
    sock->closeSocket();
    return;
  }

  if (oldSock && oldSock != sock) {
    // Only shutdown; the old receiver thread owns closeSocket().
    oldSock->shutdownSocket();
  }

  runConnectionLoop(sock, hello.peerId, sanitizedName);
}

bool ChatService::sendMessage(const std::string &text, std::string &outError) {
  if (text.size() > MAX_CHAT_MESSAGE_SIZE) {
    outError = "Message exceeds maximum size (" +
               std::to_string(MAX_CHAT_MESSAGE_SIZE) + " bytes).";
    return false;
  }

  std::uint32_t partnerId = 0;
  std::shared_ptr<ChatSession> session;
  std::shared_ptr<TcpSocket> sock;

  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    if (currentPartnerId_ == 0) {
      outError = "No active chat partner.";
      return false;
    }
    auto it = sessions_.find(currentPartnerId_);
    if (it == sessions_.end() || !it->second->activeSock ||
        !it->second->activeSock->isValid()) {
      currentPartnerId_ = 0;
      outError = "Chat partner is not connected.";
      return false;
    }
    partnerId = currentPartnerId_;
    session = it->second;
    sock = session->activeSock;
  }

  ChatMessagePacket msg;
  msg.text = text;
  bool sent = false;
  {
    std::lock_guard<std::mutex> sendLock(session->sendMutex);
    sent = sendPacket(*sock, msg);
  }

  if (!sent) {
    {
      std::lock_guard<std::mutex> lock(sessionsMutex_);
      if (session->activeSock == sock) {
        session->activeSock.reset();
        if (currentPartnerId_ == partnerId) {
          currentPartnerId_ = 0;
        }
      }
    }
    // Only shutdown; runConnectionLoop owns closeSocket().
    sock->shutdownSocket();
    outError = "Failed to send message to partner.";
    return false;
  }

  const std::string safeSender = sanitizeChatText(config_.localName);
  std::string formattedLine = "[" + safeSender + "] " + sanitizeChatText(text);
  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    session->history.push_back(std::move(formattedLine));
    while (config_.maxHistoryPerPeer > 0 &&
           session->history.size() > config_.maxHistoryPerPeer) {
      session->history.erase(session->history.begin());
    }
  }

  outError.clear();
  return true;
}

bool ChatService::leaveCurrentChat(std::string &outPartnerName) {
  outPartnerName.clear();
  std::shared_ptr<ChatSession> session;
  std::shared_ptr<TcpSocket> sock;

  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    if (currentPartnerId_ == 0) {
      return false;
    }
    std::uint32_t partnerId = currentPartnerId_;
    currentPartnerId_ = 0;

    auto it = sessions_.find(partnerId);
    if (it != sessions_.end()) {
      session = it->second;
      outPartnerName = session->name;
      sock = std::move(session->activeSock);
    }
  }

  if (session && sock && sock->isValid()) {
    {
      std::lock_guard<std::mutex> sendLock(session->sendMutex);
      ChatByePacket bye;
      sendPacket(*sock, bye);
    }
    // Only shutdown; runConnectionLoop owns closeSocket().
    sock->shutdownSocket();
  }

  return true;
}

void ChatService::handlePeerOffline(std::uint32_t peerId) {
  std::shared_ptr<TcpSocket> sock;
  std::string partnerName = "Peer#" + std::to_string(peerId);
  bool wasCurrent = false;

  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    auto it = sessions_.find(peerId);
    if (it != sessions_.end()) {
      if (!it->second->name.empty()) {
        partnerName = it->second->name;
      }
      sock = std::move(it->second->activeSock);
    }
    if (currentPartnerId_ == peerId) {
      currentPartnerId_ = 0;
      wasCurrent = true;
    }
  }

  if (sock) {
    // Only shutdown; runConnectionLoop owns closeSocket().
    sock->shutdownSocket();
  }

  if (wasCurrent) {
    std::function<void(std::uint32_t, const std::string &, const std::string &,
                       bool)>
        onEvent;
    {
      std::lock_guard<std::mutex> lock(callbacksMutex_);
      onEvent = callbacks_.onPartnerEvent;
    }
    invokePartnerEventSafe(onEvent, peerId, partnerName,
                           partnerName + " went offline.", true);
  }
}

bool ChatService::getCurrentPartner(PeerInfo &outPeer) const {
  std::lock_guard<std::mutex> lock(sessionsMutex_);
  if (currentPartnerId_ == 0) {
    return false;
  }
  auto it = sessions_.find(currentPartnerId_);
  if (it == sessions_.end() || !it->second->activeSock ||
      !it->second->activeSock->isValid()) {
    return false;
  }
  outPeer.peerId = it->second->peerId;
  outPeer.name = it->second->name;
  outPeer.ip = it->second->ip;
  outPeer.tcpPort = it->second->tcpPort;
  outPeer.status = PeerStatus::Online;
  return true;
}

bool ChatService::findActiveSessionByName(const std::string &name,
                                          PeerInfo &outPeer) const {
  std::lock_guard<std::mutex> lock(sessionsMutex_);
  bool found = false;
  std::uint32_t bestPeerId = 0;
  for (const auto &kv : sessions_) {
    const auto &s = kv.second;
    if (s->name == name && s->activeSock && s->activeSock->isValid()) {
      if (!found || s->peerId < bestPeerId) {
        found = true;
        bestPeerId = s->peerId;
        outPeer.peerId = s->peerId;
        outPeer.name = s->name;
        outPeer.ip = s->ip;
        outPeer.tcpPort = s->tcpPort;
        outPeer.status = PeerStatus::Online;
      }
    }
  }
  return found;
}

void ChatService::beginShutdown() {
  running_.store(false);

  struct ActiveConnection {
    std::shared_ptr<ChatSession> session;
    std::shared_ptr<TcpSocket> sock;
  };
  std::vector<ActiveConnection> activeConnections;

  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    currentPartnerId_ = 0;
    for (auto &kv : sessions_) {
      if (kv.second && kv.second->activeSock) {
        activeConnections.push_back(
            {kv.second, std::move(kv.second->activeSock)});
      }
    }
  }

  for (auto &conn : activeConnections) {
    if (conn.session && conn.sock && conn.sock->isValid()) {
      {
        std::lock_guard<std::mutex> sendLock(conn.session->sendMutex);
        ChatByePacket bye;
        sendPacket(*conn.sock, bye);
      }
      // Only shutdown; receiver thread owns closeSocket().
      conn.sock->shutdownSocket();
    }
  }
}

void ChatService::stop() {
  beginShutdown();

  decltype(workers_) remainingWorkers;
  {
    std::lock_guard<std::mutex> lock(workersMutex_);
    remainingWorkers = std::move(workers_);
    workers_.clear();
  }

  for (auto &slot : remainingWorkers) {
    if (slot && slot->thread.joinable()) {
      slot->thread.join();
    }
  }
}

std::string ChatService::sanitizeChatText(const std::string &raw) {
  std::string cleaned;
  cleaned.reserve(raw.size());

  std::size_t i = 0;
  while (i < raw.size()) {
    unsigned char ch = static_cast<unsigned char>(raw[i]);
    if (ch == 0x1B) {
      ++i;
      if (i < raw.size() && raw[i] == '[') {
        ++i;
        while (i < raw.size()) {
          unsigned char seqByte = static_cast<unsigned char>(raw[i]);
          ++i;
          if (seqByte >= 0x40 && seqByte <= 0x7E) {
            break;
          }
        }
      }
      continue;
    }

    if (ch < 32 || ch == 127) {
      ++i;
      continue;
    }

    cleaned.push_back(raw[i]);
    ++i;
  }

  return cleaned;
}

void ChatService::runConnectionLoop(std::shared_ptr<TcpSocket> sock,
                                    std::uint32_t peerId,
                                    const std::string &initialName) {
  if (!sock) {
    return;
  }

  bool leftCleanly = false;
  std::string partnerName = initialName;

  while (running_.load()) {
    PacketHeader header;
    std::vector<std::uint8_t> payload;
    auto status = recvPacket(*sock, header, payload, running_);
    if (status != RecvPacketStatus::Ok) {
      break;
    }

    if (header.type == PacketType::ChatMessage) {
      ByteRead in(payload);
      ChatMessagePacket msg;
      if (!msg.decodePayload(in) || in.remaining() != 0) {
        break;
      }

      std::string cleanText = sanitizeChatText(msg.text);
      bool isCurrent = false;
      std::size_t currentUnread = 0;

      {
        std::lock_guard<std::mutex> lock(sessionsMutex_);
        auto it = sessions_.find(peerId);
        if (it != sessions_.end()) {
          if (!it->second->name.empty()) {
            partnerName = it->second->name;
          }
          it->second->history.push_back("[" + partnerName + "] " + cleanText);
          while (config_.maxHistoryPerPeer > 0 &&
                 it->second->history.size() > config_.maxHistoryPerPeer) {
            it->second->history.erase(it->second->history.begin());
          }

          if (currentPartnerId_ == peerId) {
            isCurrent = true;
            currentUnread = 0;
          } else {
            ++it->second->unreadCount;
            currentUnread = it->second->unreadCount;
            isCurrent = false;
          }
        }
      }

      std::function<void(std::uint32_t, const std::string &,
                         const std::string &, bool, std::size_t)>
          onMsg;
      {
        std::lock_guard<std::mutex> lock(callbacksMutex_);
        onMsg = callbacks_.onMessage;
      }
      invokeMessageSafe(onMsg, peerId, partnerName, cleanText, isCurrent,
                        currentUnread);
    } else if (header.type == PacketType::ChatBye) {
      leftCleanly = true;
      break;
    }
  }

  sock->shutdownSocket();
  sock->closeSocket();

  bool hadMatchingSock = false;
  bool clearedCurrent = false;
  {
    std::lock_guard<std::mutex> lock(sessionsMutex_);
    auto it = sessions_.find(peerId);
    if (it != sessions_.end()) {
      if (!it->second->name.empty()) {
        partnerName = it->second->name;
      }
      if (it->second->activeSock == sock) {
        it->second->activeSock.reset();
        hadMatchingSock = true;
      }
    }
    if (hadMatchingSock && currentPartnerId_ == peerId) {
      currentPartnerId_ = 0;
      clearedCurrent = true;
    }
  }

  if (running_.load() && hadMatchingSock) {
    std::function<void(std::uint32_t, const std::string &, const std::string &,
                       bool)>
        onEvent;
    {
      std::lock_guard<std::mutex> lock(callbacksMutex_);
      onEvent = callbacks_.onPartnerEvent;
    }
    std::string reason = leftCleanly ? (partnerName + " left the chat.")
                                     : (partnerName + " disconnected.");
    invokePartnerEventSafe(onEvent, peerId, partnerName, reason,
                           clearedCurrent);
  }
}

void ChatService::reapFinishedWorkers() {
  decltype(workers_) finishedWorkers;
  {
    std::lock_guard<std::mutex> lock(workersMutex_);
    auto it = workers_.begin();
    while (it != workers_.end()) {
      if (*it && (*it)->done.load()) {
        finishedWorkers.push_back(std::move(*it));
        it = workers_.erase(it);
      } else {
        ++it;
      }
    }
  }

  for (auto &slot : finishedWorkers) {
    if (slot && slot->thread.joinable()) {
      slot->thread.join();
    }
  }
}
