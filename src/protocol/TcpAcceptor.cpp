#include "protocol/TcpAcceptor.hpp"
#include "protocol/TcpPacketIO.hpp"

#include <utility>
#include <vector>

namespace {

constexpr int kAcceptPollTimeoutMs = 200;
constexpr int kInitialHeaderTimeoutMs = 5000;

} // namespace

TcpAcceptor::~TcpAcceptor() {
    stop();
}

bool TcpAcceptor::start(TcpSocket listener, TcpDispatchCallbacks callbacks) {
    if (running_.load() || !listener.isValid()) {
        return false;
    }

    listener_ = std::move(listener);
    callbacks_ = std::move(callbacks);
    running_.store(true);
    acceptThread_ = std::thread(&TcpAcceptor::acceptLoop, this);
    return true;
}

void TcpAcceptor::stop() {
    running_.store(false);
    listener_.shutdownSocket();
    listener_.closeSocket();

    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }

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

bool TcpAcceptor::isRunning() const noexcept {
    return running_.load();
}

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
            continue;
        }

        SockAddr peerAddr;
        TcpSocket client = listener_.acceptClient(peerAddr);
        if (!client.isValid()) {
            continue;
        }

        reapFinishedWorkers();

        auto sockPtr = std::make_shared<TcpSocket>(std::move(client));
        std::string remoteIp = peerAddr.getIp();

        auto slot = std::make_unique<WorkerSlot>();
        WorkerSlot *rawSlot = slot.get();
        rawSlot->thread = std::thread([this, rawSlot, sockPtr, remoteIp]() {
            dispatchConnection(sockPtr, remoteIp);
            rawSlot->done.store(true);
        });

        {
            std::lock_guard<std::mutex> lock(workersMutex_);
            workers_.push_back(std::move(slot));
        }
    }
}

void TcpAcceptor::dispatchConnection(std::shared_ptr<TcpSocket> sock,
                                     const std::string &remoteIp) {
    if (!sock || !sock->isValid()) {
        return;
    }

    PacketHeader header;
    std::vector<std::uint8_t> payload;
    auto status = recvPacket(*sock, header, payload, running_, kInitialHeaderTimeoutMs);

    if (status == decltype(status)::Ok && header.type == PacketType::ChatHello) {
        ByteRead in(payload);
        ChatHelloPacket hello;
        if (hello.decodePayload(in) && in.remaining() == 0 &&
            callbacks_.onChatConnection) {
            callbacks_.onChatConnection(sock, remoteIp, hello);
            return;
        }
    } else if (status == decltype(status)::Ok && header.type == PacketType::FileMeta) {
        ByteRead in(payload);
        FileMetaPacket meta;
        if (meta.decodePayload(in) && in.remaining() == 0 &&
            callbacks_.onFileConnection) {
            callbacks_.onFileConnection(sock, remoteIp, meta);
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
