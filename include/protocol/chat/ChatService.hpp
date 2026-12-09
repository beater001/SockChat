#pragma once
#include "net/TcpSocket.hpp"
#include "protocol/chat/ChatPacket.hpp"
#include "protocol/discovery/DiscoveryService.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct ChatConfig {
  std::uint32_t localPeerId = 0;
  std::string localName = "Anonymous";
  std::uint16_t localTcpPort = 0;
  int handshakeTimeoutMs = 5000;
  std::size_t maxHistoryPerPeer = 500;
};

// All callbacks are invoked OUTSIDE ChatService::sessionsMutex_.
// Implementations must not call ChatService::stop() or destroy ChatService
// from inside a callback, and should not throw.
struct ChatCallbacks {
  // Called whenever a chat message arrives from a remote peer.
  // - isCurrentPartner == true: display "[peerName] text" immediately.
  // - isCurrentPartner == false: display "[*] New message from <peerName> (<unreadCount> unread)".
  std::function<void(std::uint32_t peerId, const std::string &peerName,
                     const std::string &text, bool isCurrentPartner,
                     std::size_t unreadCount)>
      onMessage;

  // Called when a peer leaves (/leave -> ChatBye), disconnects/crashes, or
  // disappears via DiscoveryService::onPeerOffline.
  // clearedCurrentPartner is true iff this peer was the active chat partner
  // (prompt should return to idle state).
  std::function<void(std::uint32_t peerId, const std::string &peerName,
                     const std::string &notice, bool clearedCurrentPartner)>
      onPartnerEvent;
};

struct ChatOpenResult {
  bool ok = false;
  bool reusedConnection = false;
  std::uint32_t peerId = 0;
  std::string peerName;
  std::string errorMessage;
  // Last N unread formatted lines ("[Name] text") cleared when switching to peer.
  std::vector<std::string> unreadMessages;
};

struct ChatSession {
  std::uint32_t peerId = 0;
  std::string name;
  std::string ip;
  std::uint16_t tcpPort = 0;
  std::shared_ptr<TcpSocket> activeSock;
  std::mutex sendMutex;
  std::vector<std::string> history;
  std::size_t unreadCount = 0;
};

// Manages TCP chat sessions, unread tracking, and "TCP receiver (one per connection)"
// threads for outgoing connections. Incoming connections are accepted by TcpAcceptor
// and dispatched into handleAcceptedChatConnection().
class ChatService {
public:
  explicit ChatService(ChatConfig config);
  ~ChatService();

  ChatService(const ChatService &) = delete;
  ChatService &operator=(const ChatService &) = delete;

  void setCallbacks(ChatCallbacks callbacks);

  // Opens or switches to a chat with `peer` (/chat <name|number>).
  // - Validates peer.peerId != 0, !peer.ip.empty(), peer.tcpPort != 0.
  // - Reuses an already-open activeSock if present; otherwise connects via
  //   TcpSocket::connectTo(addr, handshakeTimeoutMs), sends ChatHello, waits for
  //   ChatHelloAck, stores activeSock, and spawns 1 receiver thread.
  // - Sets currentPartnerId_ = peer.peerId, collects the last `unreadCount`
  //   messages from history, resets unreadCount = 0, and returns ChatOpenResult.
  ChatOpenResult openChat(const PeerInfo &peer);

  // Handles an incoming TCP chat connection already identified by TcpAcceptor's
  // initial ChatHello packet. Runs on TcpAcceptor's per-connection receiver thread:
  // 1. Sends ChatHelloAck back to peer; returns immediately on send failure.
  // 2. Registers/updates ChatSession for hello.peerId (with remoteIp & hello.tcpPort).
  // 3. Loops reading ChatMessage / ChatBye until disconnect or beginShutdown().
  // 4. On exit, clears session->activeSock ONLY if session->activeSock == sock
  //    (protects against simultaneous-connect race), clears currentPartnerId_ if
  //    needed, and fires onPartnerEvent.
  void handleAcceptedChatConnection(std::shared_ptr<TcpSocket> sock,
                                    const std::string &remoteIp,
                                    const ChatHelloPacket &hello);

  // Sends `text` to the current active chat partner.
  // Returns false with a user-facing `outError` if no partner is selected, the
  // socket is closed, or sending fails (in which case currentPartnerId_ is cleared).
  bool sendMessage(const std::string &text, std::string &outError);

  // Closes only the current chat partner's connection (/leave):
  // sends ChatByePacket, shuts down & closes activeSock, clears currentPartnerId_,
  // sets `outPartnerName`, and returns true. Returns false if no active partner.
  bool leaveCurrentChat(std::string &outPartnerName);

  // Hook for DiscoveryService::onPeerOffline (UDP 10s timeout or Offline packet):
  // if `peerId` has an active TCP session, shuts down its socket; if it is the
  // current partner, clears currentPartnerId_ and emits onPartnerEvent.
  void handlePeerOffline(std::uint32_t peerId);

  // Returns snapshot PeerInfo (peerId, name, ip, tcpPort) for current partner.
  // Used by /send <file> and status checks. Returns false if not in a chat.
  bool getCurrentPartner(PeerInfo &outPeer) const;

  // Looks up an existing active session by display name (fallback when /chat
  // targets a peer whose incoming TCP arrived before UDP discovery).
  bool findActiveSessionByName(const std::string &name, PeerInfo &outPeer) const;

  // Phase 1 of graceful shutdown: sets running_ = false, sends ChatByePacket
  // on all active sockets, and calls shutdownSocket() + closeSocket() to wake
  // all receiver threads (both ChatService's and TcpAcceptor's).
  void beginShutdown();

  // Phase 2 of shutdown: calls beginShutdown() if needed and joins all outgoing
  // receiver threads spawned by ChatService::openChat().
  void stop();

  // Strips control characters (0x00..0x1F except space, 0x7F) and ANSI escape
  // sequences (\033[...) from untrusted incoming chat text.
  static std::string sanitizeChatText(const std::string &raw);

private:
  struct WorkerSlot {
    std::thread thread;
    std::atomic<bool> done{false};
  };

  void runConnectionLoop(std::shared_ptr<TcpSocket> sock, std::uint32_t peerId,
                         const std::string &initialName);
  void reapFinishedWorkers();

  ChatConfig config_;
  std::atomic<bool> running_{true};

  mutable std::mutex callbacksMutex_;
  ChatCallbacks callbacks_;

  mutable std::mutex sessionsMutex_;
  std::unordered_map<std::uint32_t, std::shared_ptr<ChatSession>> sessions_;
  std::uint32_t currentPartnerId_ = 0;

  std::mutex workersMutex_;
  std::vector<std::shared_ptr<WorkerSlot>> workers_;
};
