#include "platform/NetGuard.hpp"
#include "protocol/TcpAcceptor.hpp"
#include "protocol/chat/ChatService.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

void expectTrue(bool cond, const std::string &msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

bool waitUntil(const std::function<bool()> &pred, int timeoutMs = 2000) {
    auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return pred();
}

struct BoundTcpListener {
    TcpSocket sock;
    std::uint16_t port = 0;

    explicit BoundTcpListener(const std::string &name) {
        expectTrue(sock.createListener(0, 8),
                   "Failed to bind listener port for " + name);
        SockAddr bound;
        SockLen len = bound.getStorageSize();
        expectTrue(::getsockname(sock.nativeSocket(), bound.getPointerAddr(),
                                 &len) != SOCK_ERROR,
                   "Failed to read bound port for " + name);
        port = bound.getPort();
        expectTrue(port != 0, "Bound port must be non-zero for " + name);
    }
};

struct TestNode {
    BoundTcpListener boundListener;
    PeerInfo info;
    ChatService chat;
    TcpAcceptor acceptor;

    std::mutex eventsMutex;
    std::vector<std::string> receivedMessages;
    std::atomic<std::size_t> lastUnreadCount{0};
    std::atomic<int> partnerEvents{0};
    std::atomic<bool> lastEventWasCurrent{false};

    TestNode(std::uint32_t id, const std::string &name, std::uint16_t /*startPort*/)
        : boundListener(name),
          chat(ChatConfig{id, name, boundListener.port, 2000, 50}) {
        info.peerId = id;
        info.name = name;
        info.ip = "127.0.0.1";
        info.tcpPort = boundListener.port;
        info.status = PeerStatus::Online;

        ChatCallbacks chatCb;
        chatCb.onMessage = [this](std::uint32_t, const std::string &senderName,
                                  const std::string &text, bool,
                                  std::size_t unreadCount) {
            lastUnreadCount.store(unreadCount);
            std::lock_guard<std::mutex> lock(eventsMutex);
            receivedMessages.push_back("[" + senderName + "] " + text);
        };
        chatCb.onPartnerEvent = [this](std::uint32_t, const std::string &,
                                       const std::string &, bool isCurrent) {
            lastEventWasCurrent.store(isCurrent);
            partnerEvents.fetch_add(1);
        };
        chat.setCallbacks(std::move(chatCb));

        TcpDispatchCallbacks dispatchCb;
        dispatchCb.onChatConnection =
            [this](std::shared_ptr<TcpSocket> sock, const std::string &remoteIp,
                   const ChatHelloPacket &hello) {
                chat.handleAcceptedChatConnection(std::move(sock), remoteIp,
                                                  hello);
            };
        expectTrue(acceptor.start(std::move(boundListener.sock),
                                  std::move(dispatchCb)),
                   "Acceptor start failed for " + name);
    }

    ~TestNode() {
        chat.beginShutdown();
        acceptor.stop();
        chat.stop();
    }
};

void testHandshakeAndBidirectionalMessaging() {
    TestNode quan(1, "Quan", 24100);
    TestNode minh(2, "Minh", 24200);

    ChatOpenResult openRes = quan.chat.openChat(minh.info);
    expectTrue(openRes.ok, "Quan openChat(Minh) should succeed");
    expectTrue(!openRes.reusedConnection && openRes.peerId == minh.info.peerId &&
                   openRes.peerName == "Minh",
               "Quan openChat(Minh) populates result fields");

    std::string err;
    expectTrue(quan.chat.sendMessage("Chao Minh!", err),
               "Quan sendMessage should succeed");

    expectTrue(waitUntil([&]() {
                   std::lock_guard<std::mutex> lock(minh.eventsMutex);
                   return minh.receivedMessages.size() == 1;
               }),
               "Minh should receive message from Quan");

    ChatOpenResult minhOpen = minh.chat.openChat(quan.info);
    expectTrue(minhOpen.ok, "Minh openChat(Quan) should succeed");
    expectTrue(minhOpen.reusedConnection && minhOpen.peerId == quan.info.peerId &&
                   minhOpen.peerName == "Quan",
               "Minh openChat(Quan) reuses incoming socket and populates fields");
    expectTrue(minhOpen.unreadMessages.size() == 1 &&
                   minhOpen.unreadMessages[0] == "[Quan] Chao Minh!",
               "Minh should replay 1 unread message from Quan");

    expectTrue(minh.chat.sendMessage("Chao Quan!", err),
               "Minh sendMessage should succeed");
    expectTrue(waitUntil([&]() {
                   std::lock_guard<std::mutex> lock(quan.eventsMutex);
                   return quan.receivedMessages.size() == 1 &&
                          quan.receivedMessages[0] == "[Minh] Chao Quan!";
               }),
               "Quan should receive reply from Minh");
}

void testThreePeerUnreadReplay() {
    TestNode quan(1, "Quan", 24300);
    TestNode minh(2, "Minh", 24400);
    TestNode huy(3, "Huy", 24500);

    // Minh đang chat với Huy
    expectTrue(minh.chat.openChat(huy.info).ok, "Minh openChat(Huy)");

    // Quan mở chat với Minh và gửi 2 tin nhắn
    expectTrue(quan.chat.openChat(minh.info).ok, "Quan openChat(Minh)");
    std::string err;
    expectTrue(quan.chat.sendMessage("Tin nhan 1", err), "Quan msg 1");
    expectTrue(quan.chat.sendMessage("Tin nhan 2", err), "Quan msg 2");

    expectTrue(waitUntil([&]() {
                   std::lock_guard<std::mutex> lock(minh.eventsMutex);
                   return minh.receivedMessages.size() == 2;
               }),
               "Minh should receive 2 background messages from Quan");
    expectTrue(minh.lastUnreadCount.load() == 2,
               "Minh onMessage callback reports unreadCount == 2");

    PeerInfo activePartner;
    expectTrue(minh.chat.getCurrentPartner(activePartner) &&
                   activePartner.peerId == huy.info.peerId,
               "Minh current partner must remain Huy");

    // Minh chuyển sang chat với Quan -> replay 2 tin chưa đọc và reset unreadCount == 0
    ChatOpenResult switchRes = minh.chat.openChat(quan.info);
    expectTrue(switchRes.ok, "Minh switch to Quan");
    expectTrue(switchRes.unreadMessages.size() == 2,
               "Replay 2 unread messages from Quan");
    expectTrue(switchRes.unreadMessages[0] == "[Quan] Tin nhan 1" &&
                   switchRes.unreadMessages[1] == "[Quan] Tin nhan 2",
               "Replayed messages match exact order");

    // Mở lại lần nữa phải không còn tin nhắn chưa đọc
    ChatOpenResult secondOpen = minh.chat.openChat(quan.info);
    expectTrue(secondOpen.ok && secondOpen.unreadMessages.empty(),
               "Unread count must be reset to 0 after replay");
}

void testLeaveResetsBothSides() {
    TestNode quan(1, "Quan", 24600);
    TestNode minh(2, "Minh", 24700);

    expectTrue(quan.chat.openChat(minh.info).ok, "Quan openChat(Minh)");
    expectTrue(minh.chat.openChat(quan.info).ok, "Minh openChat(Quan)");

    std::string leftName;
    expectTrue(quan.chat.leaveCurrentChat(leftName), "Quan leaveCurrentChat");
    expectTrue(leftName == "Minh", "leaveCurrentChat outputs partner name");

    PeerInfo tmp;
    expectTrue(!quan.chat.getCurrentPartner(tmp),
               "Quan currentPartner reset after /leave");
    expectTrue(waitUntil([&]() { return !minh.chat.getCurrentPartner(tmp); }),
               "Minh currentPartner reset after receiving ChatBye");
    expectTrue(waitUntil([&]() { return minh.partnerEvents.load() >= 1; }) &&
                   minh.lastEventWasCurrent.load(),
               "Minh notified with isCurrent == true");
}

void testAbruptCloseAndPeerOffline() {
    // 1. Abrupt socket close
    {
        TestNode minh(2, "Minh", 24800);
        {
            TestNode quan(1, "Quan", 24900);
            expectTrue(minh.chat.openChat(quan.info).ok, "Minh openChat(Quan)");
            // Quan bị hủy đột ngột khi ra khỏi scope
        }
        PeerInfo tmp;
        expectTrue(waitUntil([&]() { return !minh.chat.getCurrentPartner(tmp); }),
                   "Minh cleans up currentPartner on abrupt disconnect");
        expectTrue(waitUntil([&]() { return minh.partnerEvents.load() >= 1; }) &&
                       minh.lastEventWasCurrent.load(),
                   "Minh emits onPartnerEvent on abrupt disconnect");
    }

    // 2. handlePeerOffline
    {
        TestNode minh(2, "Minh", 25000);
        TestNode huy(3, "Huy", 25100);
        expectTrue(minh.chat.openChat(huy.info).ok, "Minh openChat(Huy)");

        minh.chat.handlePeerOffline(huy.info.peerId);
        PeerInfo tmp;
        expectTrue(!minh.chat.getCurrentPartner(tmp),
                   "handlePeerOffline clears currentPartner");
        expectTrue(minh.partnerEvents.load() >= 1 &&
                       minh.lastEventWasCurrent.load(),
                   "handlePeerOffline emits onPartnerEvent(..., true)");
    }
}

void testSanitizeChatText() {
    std::string dirty = "\033[31;1mCanh bao\033[0m\x1b[2J Noi dung\r\n\t\x07\x7f!";
    std::string clean = ChatService::sanitizeChatText(dirty);
    expectTrue(clean == "Canh bao Noi dung!",
               "sanitizeChatText strips ANSI CSI and control chars");

    std::string utf8 = "Xin chào Trọng!";
    expectTrue(ChatService::sanitizeChatText(utf8) == utf8,
               "sanitizeChatText preserves valid UTF-8");
}

void testSimultaneousConnectAndOversizeRejection() {
    // 1. Simultaneous openChat tie-breaker keeps one healthy session alive
    TestNode a(10, "Alpha", 25200);
    TestNode b(20, "Beta", 25300);

    ChatOpenResult resA;
    ChatOpenResult resB;
    std::thread tA([&]() { resA = a.chat.openChat(b.info); });
    std::thread tB([&]() { resB = b.chat.openChat(a.info); });
    tA.join();
    tB.join();

    // Give winning direction a moment to settle on both peers.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    expectTrue(resA.ok || resB.ok, "At least one simultaneous openChat succeeds");

    // Ensure Alpha -> Beta can still exchange messages cleanly.
    if (!a.chat.openChat(b.info).ok) {
        expectTrue(false, "Alpha openChat(Beta) after simultaneous connect");
    }
    std::string err;
    expectTrue(a.chat.sendMessage("hello-after-race", err),
               "Alpha sends after simultaneous connect");
    expectTrue(waitUntil([&]() {
                   std::lock_guard<std::mutex> lock(b.eventsMutex);
                   return !b.receivedMessages.empty();
               }),
               "Beta receives after simultaneous connect");

    // 2. Oversized > 65535B message rejected instead of silently truncated
    std::string huge(MAX_CHAT_MESSAGE_SIZE + 1, 'x');
    expectTrue(!a.chat.sendMessage(huge, err),
               "sendMessage rejects message > MAX_CHAT_MESSAGE_SIZE");
    expectTrue(!err.empty(), "oversize rejection sets error message");

    // 3. ack.peerId mismatch rejected
    TestNode spoof(99, "Spoof", 25400);
    PeerInfo wrongPeer = spoof.info;
    wrongPeer.peerId = 77;
    ChatOpenResult mismatchRes = a.chat.openChat(wrongPeer);
    expectTrue(!mismatchRes.ok, "openChat rejects mismatched ack.peerId");
}

} // namespace

int main() {
    NetGuard netGuard;
    if (!netGuard.ok) {
        return 1;
    }

    testHandshakeAndBidirectionalMessaging();
    testThreePeerUnreadReplay();
    testLeaveResetsBothSides();
    testAbruptCloseAndPeerOffline();
    testSanitizeChatText();
    testSimultaneousConnectAndOversizeRejection();

    std::cout << "[PASS] All test_chat_service integration tests passed!\n";
    return 0;
}
