#include "protocol/chat/ChatService.hpp"
#include "protocol/TcpPacketIO.hpp"

// TODO(Trọng): Implement ChatService session management, handshake, unread replay,
// disconnect handling, and text sanitization.

ChatService::ChatService(ChatConfig config) : config_(std::move(config)) {}

ChatService::~ChatService() { stop(); }

void ChatService::setCallbacks(ChatCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  callbacks_ = std::move(callbacks);
}

ChatOpenResult ChatService::openChat(const PeerInfo &peer) {
  // TODO(Trọng):
  // 1. Validate peer.peerId != 0, !peer.ip.empty(), peer.tcpPort != 0
  // 2. Check under sessionsMutex_ whether session already has valid activeSock
  // 3. If not connected:
  //      a) Create std::make_shared<TcpSocket>()
  //      b) connectTo(SockAddr(peer.ip, peer.tcpPort, AF_INET), config_.handshakeTimeoutMs)
  //      c) Send ChatHelloPacket (localPeerId, localTcpPort, localName)
  //      d) recvPacket(...) waiting for ChatHelloAckPacket (handshakeTimeoutMs)
  //      e) Store activeSock in ChatSession and spawn receiver thread calling runConnectionLoop
  // 4. Update currentPartnerId_ = peer.peerId, extract last `unreadCount` lines
  //    from session->history into result.unreadMessages, reset unreadCount = 0.
  (void)peer;
  ChatOpenResult res;
  res.ok = false;
  res.errorMessage = "ChatService::openChat is not implemented yet.";
  return res;
}

void ChatService::handleAcceptedChatConnection(std::shared_ptr<TcpSocket> sock,
                                               const std::string &remoteIp,
                                               const ChatHelloPacket &hello) {
  // TODO(Trọng):
  // 1. Send ChatHelloAckPacket(localPeerId, localTcpPort, localName) on *sock
  // 2. Sanitize hello.name, create/update ChatSession (ip = remoteIp, tcpPort = hello.tcpPort)
  //    and set activeSock = sock (closing any old sock if replaced)
  // 3. Call runConnectionLoop(sock, hello.peerId, sanitizedName)
  (void)sock;
  (void)remoteIp;
  (void)hello;
}

bool ChatService::sendMessage(const std::string &text, std::string &outError) {
  // TODO(Trọng):
  // 1. Look up currentPartnerId_ and session->activeSock under sessionsMutex_
  // 2. Unlock sessionsMutex_, lock session->sendMutex, sendPacket(*sock, ChatMessagePacket{text})
  // 3. If send fails: clear activeSock (if still == sock), clear currentPartnerId_, set outError, return false
  // 4. Append "[localName] " + sanitizeChatText(text) to session->history (capped to maxHistoryPerPeer)
  (void)text;
  outError = "ChatService::sendMessage is not implemented yet.";
  return false;
}

bool ChatService::leaveCurrentChat(std::string &outPartnerName) {
  // TODO(Trọng):
  // 1. Pop currentPartnerId_ and grab activeSock + name under sessionsMutex_
  // 2. Send ChatByePacket under session->sendMutex, then shutdownSocket() + closeSocket()
  // 3. Return true with outPartnerName set; false if no current partner.
  outPartnerName.clear();
  return false;
}

void ChatService::handlePeerOffline(std::uint32_t peerId) {
  // TODO(Trọng):
  // 1. If session exists with activeSock -> shutdownSocket() + closeSocket() and clear activeSock
  // 2. If currentPartnerId_ == peerId -> clear currentPartnerId_ and emit onPartnerEvent(..., true)
  (void)peerId;
}

bool ChatService::getCurrentPartner(PeerInfo &outPeer) const {
  std::lock_guard<std::mutex> lock(sessionsMutex_);
  if (currentPartnerId_ == 0)
    return false;
  auto it = sessions_.find(currentPartnerId_);
  if (it == sessions_.end())
    return false;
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
  for (const auto &kv : sessions_) {
    const auto &s = kv.second;
    if (s->name == name && s->activeSock && s->activeSock->isValid()) {
      outPeer.peerId = s->peerId;
      outPeer.name = s->name;
      outPeer.ip = s->ip;
      outPeer.tcpPort = s->tcpPort;
      outPeer.status = PeerStatus::Online;
      return true;
    }
  }
  return false;
}

void ChatService::beginShutdown() {
  // TODO(Trọng):
  // 1. Set running_.store(false)
  // 2. Snapshot active sockets under sessionsMutex_, clear currentPartnerId_
  // 3. For each active socket: send ChatByePacket under sendMutex, shutdownSocket(), closeSocket()
  running_.store(false);
}

void ChatService::stop() {
  beginShutdown();
  // TODO(Trọng): Move workers_ out under workersMutex_ and join all threads.
}

std::string ChatService::sanitizeChatText(const std::string &raw) {
  // TODO(Trọng): Strip ANSI CSI escape sequences (\033[...) and control chars
  // (< 32 or == 127) so untrusted incoming text cannot break the console UI.
  return raw;
}

void ChatService::runConnectionLoop(std::shared_ptr<TcpSocket> sock,
                                    std::uint32_t peerId,
                                    const std::string &initialName) {
  // TODO(Trọng):
  // 1. Loop recvPacket(*sock, header, payload, running_)
  //    - ChatMessage: sanitize text, append "[name] text" to history (capped),
  //      if currentPartnerId_ == peerId -> callback isCurrent=true, else ++unreadCount & callback isCurrent=false
  //    - ChatBye: mark leftCleanly = true and break
  // 2. Close sock; under sessionsMutex_ clear activeSock ONLY if session->activeSock == sock;
  //    if currentPartnerId_ == peerId, clear currentPartnerId_ (clearedCurrent = true)
  // 3. If running_.load() and (had matching activeSock or clearedCurrent), emit onPartnerEvent
  (void)sock;
  (void)peerId;
  (void)initialName;
}

void ChatService::reapFinishedWorkers() {
  // TODO(Trọng): Remove and join WorkerSlot entries where slot->done.load() == true.
}
