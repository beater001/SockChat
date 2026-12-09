#include "protocol/TcpAcceptor.hpp"
#include "protocol/TcpPacketIO.hpp"

// TODO(Trọng): Implement TcpAcceptor ("TCP acceptor" + "TCP receiver (one per connection)").

TcpAcceptor::~TcpAcceptor() { stop(); }

bool TcpAcceptor::start(TcpSocket listener, TcpDispatchCallbacks callbacks) {
  // TODO(Trọng):
  // 1. Reject if running_.load() or !listener.isValid()
  // 2. Move listener into listener_, store callbacks_, set running_ = true
  // 3. Launch acceptThread_ = std::thread(&TcpAcceptor::acceptLoop, this)
  (void)listener;
  (void)callbacks;
  return false;
}

void TcpAcceptor::stop() {
  // TODO(Trọng):
  // 1. Exchange running_ = false
  // 2. listener_.shutdownSocket(); listener_.closeSocket();
  // 3. Join acceptThread_ if joinable
  // 4. Move workers_ out under workersMutex_ and join all remaining worker threads
  running_.store(false);
  listener_.shutdownSocket();
  listener_.closeSocket();
  if (acceptThread_.joinable()) {
    acceptThread_.join();
  }
}

bool TcpAcceptor::isRunning() const noexcept { return running_.load(); }

std::size_t TcpAcceptor::activeConnectionCount() const {
  std::lock_guard<std::mutex> lock(workersMutex_);
  std::size_t active = 0;
  for (const auto &slot : workers_) {
    if (!slot->done.load())
      ++active;
  }
  return active;
}

void TcpAcceptor::acceptLoop() {
  // TODO(Trọng):
  // While running_.load():
  // 1. int wr = listener_.waitReadable(200); if (wr <= 0) continue/break;
  // 2. SockAddr peerAddr; TcpSocket client = listener_.acceptClient(peerAddr);
  // 3. Reap finished workers, wrap client in std::shared_ptr<TcpSocket>,
  //    spawn WorkerSlot thread calling dispatchConnection(sockPtr, peerAddr.getIp())
  //    and mark slot->done = true on exit.
}

void TcpAcceptor::dispatchConnection(std::shared_ptr<TcpSocket> sock,
                                     const std::string &remoteIp) {
  // TODO(Trọng):
  // 1. Call recvPacket(*sock, header, payload, running_, 5000)
  // 2. If Ok && header.type == PacketType::ChatHello:
  //      decode ChatHelloPacket (ensure in.remaining() == 0) and invoke
  //      callbacks_.onChatConnection(sock, remoteIp, hello)
  // 3. Else if Ok && header.type == PacketType::FileMeta:
  //      decode FileMetaPacket (ensure in.remaining() == 0) and invoke
  //      callbacks_.onFileConnection(sock, remoteIp, meta)
  // 4. Else close sock.
  (void)sock;
  (void)remoteIp;
}

void TcpAcceptor::reapFinishedWorkers() {
  // TODO(Trọng): Remove and join WorkerSlot entries where slot->done.load() == true.
}
