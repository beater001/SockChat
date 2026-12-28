#include "protocol/TcpAcceptor.hpp"
#include "protocol/TcpPacketIO.hpp"

#include <chrono>
#include <exception>
#include <utility>
#include <vector>

namespace {

constexpr int kAcceptPollTimeoutMs = 200;
constexpr int kInitialHeaderTimeoutMs = 5000;
constexpr std::size_t kMaxActiveWorkers = 128;

} // namespace

TcpAcceptor::~TcpAcceptor() { stop(); }

bool TcpAcceptor::start(TcpSocket listener, TcpDispatchCallbacks callbacks) {
  std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
  if (running_.load() || !listener.isValid()) {
    return false;
  }
  if (acceptThread_.joinable()) {
    acceptThread_.join();
  }

  listener_ = std::move(listener);
  callbacks_ = std::move(callbacks);
  running_.store(true);
  try {
    acceptThread_ = std::thread(&TcpAcceptor::acceptLoop, this);
  } catch (const std::exception &) {
    running_.store(false);
    listener_.closeSocket();
    callbacks_ = TcpDispatchCallbacks{};
    return false;
  }
  return true;
}

void TcpAcceptor::stop() {
  std::lock_guard<std::mutex> lifecycleLock(lifecycleMutex_);
  running_.store(false);
  listener_.shutdownSocket();

  if (acceptThread_.joinable()) {
    acceptThread_.join();
  }

  // Close OS listener handle only after acceptThread_ has fully exited.
  listener_.closeSocket();

  std::vector<std::shared_ptr<TcpSocket>> pendingSockets;
  decltype(workers_) remainingWorkers;
  {
    std::lock_guard<std::mutex> lock(workersMutex_);
    for (auto &slot : workers_) {
      if (slot && slot->pendingSock) {
        pendingSockets.push_back(slot->pendingSock);
      }
    }
    remainingWorkers = std::move(workers_);
    workers_.clear();
  }

  for (auto &pending : pendingSockets) {
    if (pending) {
      pending->shutdownSocket();
    }
  }

  for (auto &slot : remainingWorkers) {
    if (slot && slot->thread.joinable()) {
      slot->thread.join();
    }
  }

  callbacks_ = TcpDispatchCallbacks{};
}

bool TcpAcceptor::isRunning() const noexcept { return running_.load(); }

std::size_t TcpAcceptor::activeConnectionCount() const {
  std::lock_guard<std::mutex> lock(workersMutex_);
  std::size_t active = 0;
  for (const auto &slot : workers_) {
    if (slot && !slot->done.load()) {
      ++active;
    }
  }
  return active;
}

void TcpAcceptor::acceptLoop() {
  while (running_.load()) {
    int wr = listener_.waitReadable(kAcceptPollTimeoutMs);
    if (wr < 0) {
      break;
    }
    if (wr == 0) {
      reapFinishedWorkers();
      continue;
    }

    SockAddr peerAddr;
    TcpSocket client = listener_.acceptClient(peerAddr);
    if (!client.isValid()) {
      if (!running_.load()) {
        break;
      }
      if (netIsFatalAcceptError(listener_.lastError())) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }

    reapFinishedWorkers();

    {
      std::lock_guard<std::mutex> lock(workersMutex_);
      std::size_t active = 0;
      for (const auto &w : workers_) {
        if (w && !w->done.load()) {
          ++active;
        }
      }
      if (active >= kMaxActiveWorkers) {
        client.shutdownSocket();
        client.closeSocket();
        continue;
      }
    }

    auto sockPtr = std::make_shared<TcpSocket>(std::move(client));
    std::string remoteIp = peerAddr.getIp();

    std::shared_ptr<WorkerSlot> slot;
    try {
      slot = std::make_shared<WorkerSlot>();
      slot->pendingSock = sockPtr;
      std::lock_guard<std::mutex> lock(workersMutex_);
      if (!running_.load()) {
        sockPtr->shutdownSocket();
        sockPtr->closeSocket();
        break;
      }
      slot->thread = std::thread([this, slot, sockPtr, remoteIp]() {
        dispatchConnection(slot, sockPtr, remoteIp);
        slot->done.store(true);
      });
      workers_.push_back(slot);
    } catch (const std::exception &) {
      if (slot) {
        slot->done.store(true);
        slot->pendingSock.reset();
      }
      sockPtr->shutdownSocket();
      sockPtr->closeSocket();
    }
  }
  running_.store(false);
}

void TcpAcceptor::dispatchConnection(const std::shared_ptr<WorkerSlot> &slot,
                                     const std::shared_ptr<TcpSocket> &sock,
                                     const std::string &remoteIp) {
  auto clearPending = [this, &slot]() {
    std::lock_guard<std::mutex> lock(workersMutex_);
    if (slot) {
      slot->pendingSock.reset();
    }
  };

  if (!sock || !sock->isValid()) {
    clearPending();
    return;
  }

  PacketHeader header;
  std::vector<std::uint8_t> payload;
  auto status =
      recvPacket(*sock, header, payload, running_, kInitialHeaderTimeoutMs);

  clearPending();

  if (status == RecvPacketStatus::Ok && header.type == PacketType::ChatHello) {
    ByteRead in(payload);
    ChatHelloPacket hello;
    if (hello.decodePayload(in) && in.remaining() == 0 &&
        callbacks_.onChatConnection) {
      try {
        callbacks_.onChatConnection(sock, remoteIp, hello);
      } catch (...) {
        sock->shutdownSocket();
        sock->closeSocket();
      }
      return;
    }
  } else if (status == RecvPacketStatus::Ok &&
             header.type == PacketType::FileMeta) {
    ByteRead in(payload);
    FileMetaPacket meta;
    if (meta.decodePayload(in) && in.remaining() == 0 &&
        callbacks_.onFileConnection) {
      try {
        callbacks_.onFileConnection(sock, remoteIp, meta);
      } catch (...) {
        sock->shutdownSocket();
        sock->closeSocket();
      }
      return;
    }
  }

  sock->shutdownSocket();
  sock->closeSocket();
}

void TcpAcceptor::reapFinishedWorkers() {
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
