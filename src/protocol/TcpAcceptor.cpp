#include "protocol/TcpAcceptor.hpp"
#include "protocol/TcpPacketIO.hpp"

#include <utility>
#include <vector>

// ============================================================================
// TcpAcceptor — "Lễ tân tổng đài" dùng chung 1 cổng TCP cho cả Chat & File
// ============================================================================
// Giải thích khi vấn đáp:
// - Thay vì bắt người dùng phải mở và nhớ 2 cổng TCP khác nhau (1 cổng cho Chat,
//   1 cổng cho File), mỗi máy chỉ mở DUY NHẤT 1 cổng TCP (ví dụ 5000).
// - Mô hình đa luồng "1 Acceptor + 1 Receiver cho mỗi kết nối":
//   1. Luồng `acceptThread_` trực ở cổng chính: cứ 200ms kiểm tra xem có khách mới gõ cửa không.
//   2. Mỗi khi có khách kết nối vào, nó tạo riêng 1 luồng con chạy `dispatchConnection()`
//      (để khách đó dù mạng chậm cũng không làm kẹt các khách khác đang gõ cửa!).
//   3. Luồng con đọc GÓI TIN ĐẦU TIÊN (chờ tối đa 5 giây):
//      + Nếu là `ChatHello (0x11)` -> chuyển giao socket sang `ChatService`.
//      + Nếu là `FileMeta  (0x20)` -> chuyển giao socket sang `FileTransferService`.
//      + Nếu gửi gói lạ hoặc im lặng quá 5 giây -> đóng socket đuổi ngay!

namespace {

constexpr int kAcceptPollTimeoutMs = 200;
constexpr int kInitialHeaderTimeoutMs = 5000;

} // namespace

TcpAcceptor::~TcpAcceptor() {
    stop();
}

// Nhận quyền sở hữu socket đang LISTEN và khởi chạy luồng lễ tân `acceptLoop`.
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

// Dừng nhận khách mới, đóng cổng lắng nghe, join luồng lễ tân và gom sạch mọi luồng kết nối con.
// (Lưu ý: main.cpp gọi beginShutdown() của ChatService & FileTransferService trước hàm này
// để các luồng con đang đọc tin nhắn/file thoát ra ngay, không làm kẹt lệnh join() bên dưới).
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

// Đếm số lượng luồng kết nối đến đang hoạt động chưa kết thúc.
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

// Vòng lặp lễ tân đón khách TCP mới.
void TcpAcceptor::acceptLoop() {
    while (running_.load()) {
        // Chờ tối đa 200ms xem có khách mới không (giúp thoát mượt khi running_ == false)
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

        // Tiện tay dọn dẹp (join & giải phóng) các luồng kết nối cũ đã làm xong việc
        reapFinishedWorkers();

        auto sockPtr = std::make_shared<TcpSocket>(std::move(client));
        std::string remoteIp = peerAddr.getIp();

        // Tạo 1 WorkerSlot cho kết nối mới; khi xử lý xong sẽ tự đánh dấu done = true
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

// Đọc gói tin mở đầu trong vòng 5 giây để phân loại kết nối là Chat hay Truyền File.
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
            // Chuyển tiếp sang ChatService (luồng này sẽ tiếp tục chạy vòng lặp nhận tin nhắn chat)
            callbacks_.onChatConnection(sock, remoteIp, hello);
            return;
        }
    } else if (status == decltype(status)::Ok && header.type == PacketType::FileMeta) {
        ByteRead in(payload);
        FileMetaPacket meta;
        if (meta.decodePayload(in) && in.remaining() == 0 &&
            callbacks_.onFileConnection) {
            // Chuyển tiếp sang FileTransferService (luồng này sẽ tiếp tục nhận các mảnh FileChunk)
            callbacks_.onFileConnection(sock, remoteIp, meta);
            return;
        }
    }

    // Gói đầu không hợp lệ hoặc hết 5s không xưng danh -> đóng kết nối ngay
    sock->shutdownSocket();
    sock->closeSocket();
}

// Thu gom và join các luồng con đã hoàn thành (done == true) để không tích tụ RAM khi chạy lâu.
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
