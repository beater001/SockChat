#pragma once
#include "net/TcpSocket.hpp"
#include "protocol/chat/ChatPacket.hpp"
#include "protocol/file/FilePacket.hpp"
#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct TcpDispatchCallbacks {
  // Called on the accepted connection's receiver thread when initial packet is ChatHello.
  std::function<void(std::shared_ptr<TcpSocket> sock,
                     const std::string &remoteIp,
                     const ChatHelloPacket &hello)>
      onChatConnection;

  // Called on the accepted connection's receiver thread when initial packet is FileMeta.
  std::function<void(std::shared_ptr<TcpSocket> sock,
                     const std::string &remoteIp, const FileMetaPacket &meta)>
      onFileConnection;
};

// Implements the "TCP acceptor" + "TCP receiver (one per connection)" model:
// - Spawns 1 acceptor thread waiting on listener_ (via waitReadable(200)).
// - For each accepted TCP client, spawns 1 receiver thread that reads the first
//   framed packet (5s timeout) and dispatches to ChatService (ChatHello) or
//   FileTransferService (FileMeta).
class TcpAcceptor {
public:
  TcpAcceptor() = default;
  ~TcpAcceptor();

  TcpAcceptor(const TcpAcceptor &) = delete;
  TcpAcceptor &operator=(const TcpAcceptor &) = delete;

  // Takes ownership of a bound/listening TcpSocket and starts accepting clients.
  // Returns false if listener is invalid or acceptor is already running.
  bool start(TcpSocket listener, TcpDispatchCallbacks callbacks);

  // Stops accepting new connections, closes listener_, and joins the accept
  // thread plus all spawned per-connection receiver threads.
  // Note: active services (ChatService/FileTransferService) should have
  // beginShutdown() called first so blocking sockets wake up immediately.
  void stop();

  bool isRunning() const noexcept;
  std::size_t activeConnectionCount() const;

private:
  struct WorkerSlot {
    std::thread thread;
    std::atomic<bool> done{false};
    std::shared_ptr<TcpSocket> pendingSock;
  };

  void acceptLoop();
  void dispatchConnection(const std::shared_ptr<WorkerSlot> &slot,
                          const std::shared_ptr<TcpSocket> &sock,
                          const std::string &remoteIp);
  void reapFinishedWorkers();

  mutable std::mutex lifecycleMutex_;
  TcpSocket listener_;
  TcpDispatchCallbacks callbacks_;
  std::atomic<bool> running_{false};
  std::thread acceptThread_;

  mutable std::mutex workersMutex_;
  std::vector<std::shared_ptr<WorkerSlot>> workers_;
};
