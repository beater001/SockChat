#include "net/SockAddr.hpp"
#include "net/TcpSocket.hpp"
#include "platform/NetGuard.hpp"
#include "platform/NetPlatform.hpp"
#include "protocol/TcpAcceptor.hpp"
#include "protocol/chat/ChatService.hpp"
#include "protocol/discovery/DiscoveryPacket.hpp"
#include "protocol/discovery/DiscoveryService.hpp"
#include "protocol/file/FileTransferService.hpp"
#include "ui/ConsoleUI.hpp"

#include <atomic>
#include <cctype>
#include <csignal>
#include <cstdint>
#include <exception>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
  #include <windows.h>
#endif

namespace {

// Dải cổng TCP tự động dò nếu người dùng không truyền cờ --port
constexpr std::uint16_t AUTO_TCP_PORT_MIN = 5000;
constexpr std::uint16_t AUTO_TCP_PORT_MAX = 5030;
constexpr int TCP_LISTEN_BACKLOG = 16;

// Biến cờ toàn cục điều khiển vòng lặp chính của ứng dụng.
// Khi bấm Ctrl+C hoặc gõ /quit, g_running sẽ chuyển thành false để thoát an toàn.
std::atomic<bool> g_running{true};

extern "C" void handlePosixSignal(int /*sig*/) { g_running.store(false); }

#ifdef _WIN32
BOOL WINAPI handleWindowsConsoleCtrl(DWORD ctrlType) {
  switch (ctrlType) {
  case CTRL_C_EVENT:
  case CTRL_BREAK_EVENT:
  case CTRL_CLOSE_EVENT:
    g_running.store(false);
    return TRUE;
  default:
    return FALSE;
  }
}
#endif

void installSignalHandlers() {
  std::signal(SIGINT, handlePosixSignal);
#ifndef _WIN32
  std::signal(SIGTERM, handlePosixSignal);
#endif
#ifdef _WIN32
  ::SetConsoleCtrlHandler(handleWindowsConsoleCtrl, TRUE);
#endif
}

// ============================================================================
// Các hàm xử lý chuỗi nhỏ gọn, dễ đọc
// ============================================================================

// Cắt khoảng trắng ở 2 đầu chuỗi
std::string trimSpaces(const std::string &s) {
  std::size_t first = 0;
  while (first < s.size() &&
         (s[first] == ' ' || s[first] == '\t' || s[first] == '\r')) {
    ++first;
  }
  std::size_t last = s.size();
  while (last > first &&
         (s[last - 1] == ' ' || s[last - 1] == '\t' || s[last - 1] == '\r')) {
    --last;
  }
  return s.substr(first, last - first);
}

// Bỏ cặp dấu ngoặc kép "..." bao quanh đường dẫn file (ví dụ: /send "D:\Bai Tap\a.pdf")
std::string unquotePath(const std::string &raw) {
  std::string s = trimSpaces(raw);
  if (s.size() >= 2 &&
      ((s.front() == '"' && s.back() == '"') ||
       (s.front() == '\'' && s.back() == '\''))) {
    s = s.substr(1, s.size() - 2);
  }
  return trimSpaces(s);
}

// Đổi chuỗi tiếng Anh về chữ thường (dùng cho lệnh /status online|away)
std::string toLowerAscii(std::string s) {
  for (char &ch : s) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return s;
}

// Làm sạch tên hiển thị của mình: bỏ ký tự điều khiển và giới hạn tối đa 32 byte
// (cắt đúng ranh giới UTF-8 để không làm lỗi chữ tiếng Việt ở cuối tên).
std::string sanitizeDisplayName(const std::string &raw) {
  std::string cleaned;
  cleaned.reserve(raw.size());
  for (char rawCh : raw) {
    const auto u = static_cast<unsigned char>(rawCh);
    if (u < 32 || u == 127) {
      continue;
    }
    cleaned.push_back(rawCh);
  }
  cleaned = trimSpaces(cleaned);
  if (cleaned.size() > DISCOVERY_NAME_SIZE) {
    std::size_t cut = DISCOVERY_NAME_SIZE;
    // Nếu vị trí cắt rơi vào giữa 1 ký tự UTF-8 nhiều byte (10xxxxxx) thì lùi lại
    while (cut > 0 &&
           (static_cast<unsigned char>(cleaned[cut]) & 0xC0) == 0x80) {
      --cut;
    }
    cleaned.resize(cut);
  }
  return cleaned.empty() ? "Anonymous" : cleaned;
}

// Kiểm tra chuỗi có phải số nguyên dương (1, 2, 3...) hay không (dùng cho /chat <number>)
bool parsePositiveIndex(const std::string &s, std::size_t &outIndex) {
  if (s.empty()) {
    return false;
  }
  for (char ch : s) {
    if (!std::isdigit(static_cast<unsigned char>(ch))) {
      return false;
    }
  }
  try {
    std::size_t pos = 0;
    const unsigned long val = std::stoul(s, &pos);
    if (pos != s.size() || val == 0) {
      return false;
    }
    outIndex = static_cast<std::size_t>(val);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

// ============================================================================
// Đọc tham số dòng lệnh (CLI flags)
// ============================================================================

struct CliOptions {
  std::string name = "Anonymous";
  bool hasExplicitTcpPort = false;
  std::uint16_t tcpPort = 0;
  std::uint16_t udpPort = DEFAULT_DISCOVERY_PORT; // 45454
  std::string broadcastIp = "255.255.255.255";
  std::string downloadsDir = "downloads";
  bool showHelp = false;
};

void printCliUsage(const char *progName) {
  std::cout
      << "Usage: " << progName << " [options]\n"
      << "Options:\n"
      << "  --name <name>         Display name on LAN (default: Anonymous, max 32 bytes)\n"
      << "  --port <tcpPort>      TCP listen port (default: auto-pick free port 5000..5030)\n"
      << "  --udp-port <udpPort>  UDP discovery port (default: 45454)\n"
      << "  --broadcast <ip>      UDP broadcast IPv4 address (default: 255.255.255.255)\n"
      << "  --downloads <dir>     Directory to save received files (default: downloads)\n"
      << "  --help, -h            Show this help message\n";
}

bool parsePortNumber(const std::string &raw, std::uint16_t &outPort,
                     bool allowZero) {
  try {
    std::size_t idx = 0;
    const int val = std::stoi(raw, &idx);
    const int minVal = allowZero ? 0 : 1;
    if (idx != raw.size() || val < minVal || val > 65535) {
      return false;
    }
    outPort = static_cast<std::uint16_t>(val);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

bool parseCliArgs(int argc, char *argv[], CliOptions &outOpts) {
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--help" || arg == "-h") {
      outOpts.showHelp = true;
      return true;
    }

    // Tất cả các cờ còn lại đều cần 1 giá trị đi kèm phía sau
    if (i + 1 >= argc) {
      std::cerr << "[!] Missing value for option: " << arg << "\n";
      return false;
    }

    const std::string val = argv[++i];
    if (arg == "--name") {
      outOpts.name = sanitizeDisplayName(val);
    } else if (arg == "--port") {
      if (!parsePortNumber(val, outOpts.tcpPort, /*allowZero=*/true)) {
        std::cerr << "[!] Invalid TCP port: " << val << " (expected 0..65535)\n";
        return false;
      }
      outOpts.hasExplicitTcpPort = true;
    } else if (arg == "--udp-port") {
      if (!parsePortNumber(val, outOpts.udpPort, /*allowZero=*/false)) {
        std::cerr << "[!] Invalid UDP port: " << val << " (expected 1..65535)\n";
        return false;
      }
    } else if (arg == "--broadcast") {
      SockAddr testAddr(val, outOpts.udpPort, AF_INET);
      if (!testAddr.isValid()) {
        std::cerr << "[!] Invalid broadcast IPv4 address: " << val << "\n";
        return false;
      }
      outOpts.broadcastIp = val;
    } else if (arg == "--downloads") {
      const std::string trimmedDir = unquotePath(val);
      if (trimmedDir.empty()) {
        std::cerr << "[!] Downloads directory cannot be empty\n";
        return false;
      }
      outOpts.downloadsDir = trimmedDir;
    } else {
      std::cerr << "[!] Unknown option: " << arg << "\n";
      return false;
    }
  }
  return true;
}

// ============================================================================
// Mở cổng lắng nghe TCP (bind trước khi chạy Discovery để biết chắc cổng thật)
// ============================================================================

#ifdef _WIN32
// Lưu ý đặc thù của Windows Winsock:
// TcpSocket::createListener() bật sẵn SO_REUSEADDR. Trên Linux thì 2 app vẫn không
// thể giành chung 1 cổng đang LISTEN, nhưng trên Windows thì SO_REUSEADDR lại cho
// phép bind trùng! Vì vậy trên Windows ta thử bind nháp với SO_EXCLUSIVEADDRUSE
// trước để chắc chắn cổng này chưa bị cửa sổ SockChat nào khác trên cùng máy chiếm.
bool isTcpPortExclusivelyFreeOnWindows(std::uint16_t port) {
  if (port == 0) {
    return true;
  }
  SOCKET probe = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (probe == INVALID_SOCKET) {
    return false;
  }
  #ifdef SO_EXCLUSIVEADDRUSE
  int exclusive = 1;
  ::setsockopt(probe, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
               reinterpret_cast<const char *>(&exclusive), sizeof(exclusive));
  #endif
  SockAddr addr = SockAddr::any(port, AF_INET);
  const bool freePort =
      (::bind(probe, addr.getPointerAddr(), addr.getAddrSize()) == 0);
  ::closesocket(probe);
  return freePort;
}
#endif

bool tryBindSingleTcpPort(TcpSocket &listener, std::uint16_t requestedPort,
                          std::uint16_t &outActualPort) {
#ifdef _WIN32
  if (requestedPort != 0 && !isTcpPortExclusivelyFreeOnWindows(requestedPort)) {
    return false;
  }
#endif
  if (!listener.createListener(requestedPort, TCP_LISTEN_BACKLOG)) {
    return false;
  }

  // Đọc lại cổng thực tế từ hệ điều hành (hữu ích cả khi truyền --port 0)
  SockAddr boundAddr;
  SockLen addrLen = boundAddr.getStorageSize();
  if (::getsockname(listener.nativeSocket(), boundAddr.getPointerAddr(),
                    &addrLen) == SOCK_ERROR) {
    listener.closeSocket();
    return false;
  }
  outActualPort = boundAddr.getPort();
  return outActualPort != 0;
}

bool bindTcpListener(TcpSocket &listener, const CliOptions &opts,
                     std::uint16_t &outActualPort) {
  if (opts.hasExplicitTcpPort) {
    if (!tryBindSingleTcpPort(listener, opts.tcpPort, outActualPort)) {
      std::cerr << "[!] Cannot bind TCP port " << opts.tcpPort
                << " (port may already be in use).\n";
      return false;
    }
    return true;
  }

  // Không truyền --port -> tự động dò cổng trống từ 5000 đến 5030
  for (std::uint16_t port = AUTO_TCP_PORT_MIN; port <= AUTO_TCP_PORT_MAX;
       ++port) {
    if (tryBindSingleTcpPort(listener, port, outActualPort)) {
      return true;
    }
  }

  std::cerr << "[!] No free TCP port available in range " << AUTO_TCP_PORT_MIN
            << ".." << AUTO_TCP_PORT_MAX
            << ". Please specify one with --port <port>.\n";
  return false;
}

// ============================================================================
// Các hàm xử lý từng câu lệnh của người dùng trong Console
// ============================================================================

std::string buildHelpText() {
  return "Available commands:\n"
         "  /list                 Show online peers on LAN\n"
         "  /chat <name|number>   Connect or switch chat to a peer\n"
         "  /send <file>          Send a file to the current chat partner (quotes \"...\" supported)\n"
         "  /leave                Close chat with the current partner\n"
         "  /status <online|away> Update and broadcast your presence status\n"
         "  /help                 Show this command guide\n"
         "  /quit                 Disconnect cleanly and exit\n"
         "  <text>                Send a chat message to the current partner";
}

// Lệnh 1: /list
void handleListCommand(ConsoleUI &ui, DiscoveryService &discovery,
                       std::vector<PeerInfo> &lastListedPeers) {
  lastListedPeers = discovery.getOnlinePeers();
  if (lastListedPeers.empty()) {
    ui.printLine("[*] No other peers online.");
    return;
  }

  std::ostringstream oss;
  oss << "[*] Online peers (" << lastListedPeers.size() << "):";
  for (std::size_t i = 0; i < lastListedPeers.size(); ++i) {
    const PeerInfo &p = lastListedPeers[i];
    oss << "\n  " << (i + 1) << ". " << p.name << "  (" << p.ip << ":"
        << p.tcpPort << ")  [" << peerStatusToString(p.status) << "]";
  }
  ui.printLine(oss.str());
}

// Hàm phụ cho lệnh /chat: tìm PeerInfo theo số thứ tự (1..N) hoặc theo tên
bool resolvePeerForChat(const std::string &targetArg,
                        DiscoveryService &discovery, ChatService &chatService,
                        std::vector<PeerInfo> &lastListedPeers,
                        PeerInfo &outPeer, std::string &outError) {
  const std::vector<PeerInfo> currentPeers = discovery.getOnlinePeers();

  // Cách 1: Người dùng gõ số thứ tự (ví dụ: /chat 1)
  std::size_t index = 0;
  if (parsePositiveIndex(targetArg, index)) {
    // Ưu tiên đối chiếu theo bảng /list gần nhất người dùng vừa nhìn thấy;
    // nếu người dùng chưa gõ /list lần nào thì lấy danh sách online hiện tại.
    if (lastListedPeers.empty()) {
      lastListedPeers = currentPeers;
    }
    if (index < 1 || index > lastListedPeers.size()) {
      outError = "Invalid peer number " + targetArg +
                 ". Type /list to check online peers.";
      return false;
    }

    PeerInfo chosen = lastListedPeers[index - 1];
    // Cập nhật lại IP / port mới nhất nếu peer này vẫn đang trong danh sách online
    for (const PeerInfo &p : currentPeers) {
      if (p.peerId == chosen.peerId) {
        outPeer = p;
        return true;
      }
    }
    outError = "Peer \"" + chosen.name + "\" is no longer online.";
    return false;
  }

  // Cách 2: Người dùng gõ tên (ví dụ: /chat Bob)
  std::vector<PeerInfo> matches;
  for (const PeerInfo &p : currentPeers) {
    if (p.name == targetArg) {
      matches.push_back(p);
    }
  }

  if (matches.size() > 1) {
    // Có từ 2 người trở lên trùng tên -> cập nhật bảng số thứ tự và nhắc chọn theo số
    lastListedPeers = currentPeers;
    outError = "Multiple peers are named \"" + targetArg +
               "\". Run /list and use /chat <number> to pick the right one.";
    return false;
  }

  if (matches.size() == 1) {
    outPeer = matches[0];
    return true;
  }

  // Fallback: trường hợp máy bên kia đã chủ động kết nối TCP tới mình trước khi
  // gói UDP broadcast của họ kịp tới -> tìm trong các phiên chat TCP đang mở sẵn.
  if (chatService.findActiveSessionByName(targetArg, outPeer)) {
    return true;
  }

  outError = "Peer \"" + targetArg + "\" not found. Run /list to see online peers.";
  return false;
}

// Lệnh 2: /chat <name|number>
void handleChatCommand(const std::string &arg, ConsoleUI &ui,
                       DiscoveryService &discovery, ChatService &chatService,
                       std::vector<PeerInfo> &lastListedPeers) {
  if (arg.empty()) {
    ui.printLine("[!] Usage: /chat <name|number>");
    return;
  }

  PeerInfo targetPeer;
  std::string resolveErr;
  if (!resolvePeerForChat(arg, discovery, chatService, lastListedPeers,
                          targetPeer, resolveErr)) {
    ui.printLine("[!] " + resolveErr);
    return;
  }

  const ChatOpenResult res = chatService.openChat(targetPeer);
  if (!res.ok) {
    ui.printLine("[!] Failed to open chat with " + targetPeer.name + ": " +
                 res.errorMessage);
    return;
  }

  const std::string displayName =
      res.peerName.empty() ? targetPeer.name : res.peerName;
  if (res.reusedConnection) {
    ui.printLine("[*] Switched active chat to " + displayName + ".");
  } else {
    ui.printLine("[*] Connected to " + displayName + " (" + targetPeer.ip +
                 ":" + std::to_string(targetPeer.tcpPort) + ").");
  }

  // Nếu trước đó peer này có nhắn tin lúc mình đang bận chat với người khác,
  // hiển thị lại toàn bộ các dòng tin nhắn chưa đọc.
  if (!res.unreadMessages.empty()) {
    std::ostringstream oss;
    oss << "[*] Unread messages (" << res.unreadMessages.size() << "):";
    for (const std::string &msgLine : res.unreadMessages) {
      oss << "\n" << msgLine;
    }
    ui.printLine(oss.str());
  }
}

// Lệnh 3: /send <file>
void handleSendCommand(const std::string &arg, ConsoleUI &ui,
                       ChatService &chatService,
                       FileTransferService &fileService) {
  const std::string filePath = unquotePath(arg);
  if (filePath.empty()) {
    ui.printLine("[!] Usage: /send <file_path>");
    return;
  }

  PeerInfo partner;
  if (!chatService.getCurrentPartner(partner)) {
    ui.printLine(
        "[!] No active chat partner. Use /chat <name|number> before sending a file.");
    return;
  }

  std::string err;
  if (!fileService.sendFileAsync(partner, filePath, err)) {
    ui.printLine("[!] Cannot send file: " + err);
    return;
  }

  // sendFileAsync chạy ngầm trên luồng riêng để bạn vẫn tiếp tục gõ chat bình thường
  ui.printLine("[*] Queued file transfer to " + partner.name + ": \"" +
               filePath + "\"");
}

// Lệnh 4: /leave
void handleLeaveCommand(ConsoleUI &ui, ChatService &chatService) {
  std::string partnerName;
  if (chatService.leaveCurrentChat(partnerName)) {
    ui.printLine("[*] Left chat with " + partnerName + ".");
  } else {
    ui.printLine("[!] You are not currently in an active chat.");
  }
}

// Lệnh 5: /status <online|away>
void handleStatusCommand(const std::string &arg, ConsoleUI &ui,
                         DiscoveryService &discovery) {
  const std::string mode = toLowerAscii(arg);
  if (mode == "online") {
    discovery.setStatus(PeerStatus::Online);
    ui.printLine("[*] Your status is now online.");
  } else if (mode == "away") {
    discovery.setStatus(PeerStatus::Away);
    ui.printLine("[*] Your status is now away.");
  } else {
    ui.printLine("[!] Usage: /status <online|away>");
  }
}

} // namespace

int main(int argc, char *argv[]) {
  // 1. Đọc và kiểm tra tham số dòng lệnh
  CliOptions opts;
  if (!parseCliArgs(argc, argv, opts)) {
    printCliUsage(argv[0]);
    return 1;
  }
  if (opts.showHelp) {
    printCliUsage(argv[0]);
    return 0;
  }

  // 2. Khởi tạo thư viện mạng của hệ điều hành (WSAStartup trên Windows / bỏ qua SIGPIPE trên Linux)
  NetGuard netGuard;
  if (!netGuard.ok) {
    std::cerr << "[!] Network initialization failed.\n";
    return 1;
  }

  // Đăng ký bắt Ctrl+C để thoát sạch, không bỏ sót tiến trình ngầm
  installSignalHandlers();

  // 3. Mở cổng TCP Listener TRƯỚC TIÊN để biết chính xác cổng TCP thực tế của máy mình,
  //    sau đó mới truyền cổng này cho UDP Discovery quảng bá ra mạng LAN.
  TcpSocket tcpListener;
  std::uint16_t actualTcpPort = 0;
  if (!bindTcpListener(tcpListener, opts, actualTcpPort)) {
    return 1;
  }

  // 4. Khởi tạo giao diện ConsoleUI và 4 service chính
  ConsoleUI ui;

  DiscoveryConfig discCfg;
  discCfg.localName = opts.name;
  discCfg.localTcpPort = actualTcpPort;
  discCfg.udpPort = opts.udpPort;
  discCfg.broadcastIp = opts.broadcastIp;
  DiscoveryService discovery(discCfg);

  ChatConfig chatCfg;
  chatCfg.localPeerId = discovery.localPeerId();
  chatCfg.localName = opts.name;
  chatCfg.localTcpPort = actualTcpPort;
  ChatService chatService(chatCfg);

  FileTransferConfig fileCfg;
  fileCfg.localPeerId = discovery.localPeerId();
  fileCfg.localName = opts.name;
  fileCfg.downloadsDir = opts.downloadsDir;
  FileTransferService fileService(fileCfg);

  TcpAcceptor tcpAcceptor;

  // --- Nối callback từ ChatService ra màn hình ConsoleUI ---
  ChatCallbacks chatCbs;
  chatCbs.onMessage = [&](std::uint32_t /*peerId*/, const std::string &peerName,
                          const std::string &text, bool isCurrentPartner,
                          std::size_t unreadCount) {
    if (isCurrentPartner) {
      ui.printLine("[" + peerName + "] " + text);
    } else {
      ui.printLine("[*] New message from " + peerName + " (" +
                   std::to_string(unreadCount) + " unread)");
    }
  };
  chatCbs.onPartnerEvent = [&](std::uint32_t /*peerId*/,
                               const std::string &peerName,
                               const std::string &notice,
                               bool /*clearedCurrentPartner*/) {
    if (notice.empty()) {
      ui.printLine("[*] Chat session with " + peerName + " ended.");
    } else if (notice.front() == '[') {
      ui.printLine(notice);
    } else {
      ui.printLine("[*] " + notice);
    }
  };
  chatService.setCallbacks(std::move(chatCbs));

  // --- Nối callback từ FileTransferService ra màn hình ConsoleUI ---
  FileTransferCallbacks fileCbs;
  fileCbs.onSendStarted = [&](std::uint64_t /*transferId*/,
                              const std::string &fileName,
                              std::uint64_t totalBytes) {
    ui.printLine("[*] Sending \"" + fileName + "\" (" +
                 FileTransferService::formatByteSize(totalBytes) + ")...");
  };
  fileCbs.onSendProgress = [&](std::uint64_t /*transferId*/,
                               const std::string &fileName,
                               std::uint64_t sentBytes,
                               std::uint64_t totalBytes, int percent) {
    ui.printLine("[*] Upload \"" + fileName + "\": " + std::to_string(percent) +
                 "% (" + FileTransferService::formatByteSize(sentBytes) +
                 " / " + FileTransferService::formatByteSize(totalBytes) + ")");
  };
  fileCbs.onSendCompleted = [&](std::uint64_t /*transferId*/,
                                const std::string &fileName,
                                std::uint64_t totalBytes) {
    ui.printLine("[+] File sent: \"" + fileName + "\" (" +
                 FileTransferService::formatByteSize(totalBytes) + ")");
  };
  fileCbs.onSendFailed = [&](std::uint64_t /*transferId*/,
                             const std::string &fileName,
                             const std::string &reason) {
    ui.printLine("[!] File send failed (\"" + fileName + "\"): " + reason);
  };
  fileCbs.onFileReceived = [&](std::uint64_t /*transferId*/,
                               const std::string &senderName,
                               const std::string &savedPath,
                               std::uint64_t totalBytes) {
    ui.printLine("[+] Received file from " + senderName + " -> \"" + savedPath +
                 "\" (" + FileTransferService::formatByteSize(totalBytes) +
                 ")");
  };
  fileCbs.onReceiveFailed = [&](std::uint64_t /*transferId*/,
                                const std::string &fileName,
                                const std::string &reason) {
    ui.printLine("[!] Failed receiving \"" + fileName + "\": " + reason);
  };
  fileService.setCallbacks(std::move(fileCbs));

  // --- Nối callback từ DiscoveryService ra ConsoleUI & báo cho ChatService khi peer tắt máy ---
  DiscoveryCallbacks discCbs;
  discCbs.onPeerOnline = [&](const PeerInfo &p) {
    ui.printLine("[+] " + p.name + " (" + p.ip + ":" +
                 std::to_string(p.tcpPort) + ") is " +
                 peerStatusToString(p.status));
  };
  discCbs.onPeerOffline = [&](const PeerInfo &p) {
    chatService.handlePeerOffline(p.peerId);
    ui.printLine("[-] " + p.name + " (" + p.ip + ":" +
                 std::to_string(p.tcpPort) + ") went offline");
  };
  discCbs.onPeerStatusChanged = [&](const PeerInfo &p) {
    ui.printLine("[~] " + p.name + " (" + p.ip + ":" +
                 std::to_string(p.tcpPort) + ") changed status to " +
                 peerStatusToString(p.status));
  };
  discCbs.onError = [&](const std::string &err) {
    ui.printLine("[!] Discovery error: " + err);
  };
  discovery.setCallbacks(std::move(discCbs));

  // 5. Khởi chạy TcpAcceptor trước (để sẵn sàng đón kết nối ngay khi người khác thấy mình),
  //    sau đó mới bật UDP DiscoveryService phát sóng lên LAN.
  TcpDispatchCallbacks tcpCbs;
  tcpCbs.onChatConnection = [&](std::shared_ptr<TcpSocket> sock,
                                const std::string &remoteIp,
                                const ChatHelloPacket &hello) {
    chatService.handleAcceptedChatConnection(std::move(sock), remoteIp, hello);
  };
  tcpCbs.onFileConnection = [&](std::shared_ptr<TcpSocket> sock,
                                const std::string &remoteIp,
                                const FileMetaPacket &meta) {
    fileService.handleAcceptedFileConnection(std::move(sock), remoteIp, meta);
  };

  // Nếu nhánh của Trọng chưa merge TcpAcceptor (hàm start() stub trả về false và tự đóng socket),
  // ta giữ tạm cổng TCP bằng fallbackPortGuard để khi bạn mở 2 cửa sổ test trên cùng máy
  // cửa sổ thứ 2 vẫn tự động nhảy sang cổng 5001 thay vì trùng 5000.
  TcpSocket fallbackPortGuard;
  const bool acceptorStarted =
      tcpAcceptor.start(std::move(tcpListener), std::move(tcpCbs));
  if (!acceptorStarted) {
    fallbackPortGuard.createListener(actualTcpPort, TCP_LISTEN_BACKLOG);
  }

  if (!discovery.start()) {
    std::cerr << "[!] Failed to start UDP Discovery on port " << opts.udpPort
              << ".\n";
    tcpAcceptor.stop();
    fallbackPortGuard.closeSocket();
    return 1;
  }

  // In bảng thông tin khởi động và vẽ dấu nhắc "> " đầu tiên
  {
    std::ostringstream banner;
    banner << "========================================\n"
           << " SockChat LAN Messenger & File Sharing\n"
           << "========================================\n"
           << "[*] Name      : " << opts.name << "\n"
           << "[*] Peer ID   : " << discovery.localPeerId() << "\n"
           << "[*] TCP Port  : " << actualTcpPort << "\n"
           << "[*] UDP Port  : " << opts.udpPort << " (broadcast "
           << opts.broadcastIp << ")\n"
           << "[*] Downloads : " << opts.downloadsDir << "\n";
    if (!acceptorStarted) {
      banner << "[!] Note      : TcpAcceptor is not active yet (stub mode).\n";
    }
    banner << "Type /help to see all commands.";
    ui.printLine(banner.str());
  }
  if (!ui.isInteractive()) {
    // Ở chế độ interactive, ui.printLine() phía trên đã vẽ sẵn "> " ở cuối.
  }

  // 6. Vòng lặp đọc và xử lý 8 lệnh CLI của người dùng
  std::vector<PeerInfo> lastListedPeers;
  std::string rawLine;

  while (ui.readLine(rawLine, g_running)) {
    const std::string trimmed = trimSpaces(rawLine);
    if (trimmed.empty()) {
      ui.showPrompt();
      continue;
    }

    // Nếu dòng bắt đầu bằng '/' -> đây là lệnh điều khiển
    if (trimmed.front() == '/') {
      // Tách từ khóa lệnh (ví dụ "/chat") và phần tham số phía sau (ví dụ "Bob")
      std::size_t spacePos = 0;
      while (spacePos < trimmed.size() && trimmed[spacePos] != ' ' &&
             trimmed[spacePos] != '\t') {
        ++spacePos;
      }
      const std::string cmd = toLowerAscii(trimmed.substr(0, spacePos));
      const std::string arg =
          (spacePos < trimmed.size()) ? trimSpaces(trimmed.substr(spacePos + 1))
                                      : std::string{};

      if (cmd == "/list") {
        if (!arg.empty()) {
          ui.printLine("[!] Usage: /list");
        } else {
          handleListCommand(ui, discovery, lastListedPeers);
        }
      } else if (cmd == "/chat") {
        handleChatCommand(arg, ui, discovery, chatService, lastListedPeers);
      } else if (cmd == "/send") {
        handleSendCommand(arg, ui, chatService, fileService);
      } else if (cmd == "/leave") {
        if (!arg.empty()) {
          ui.printLine("[!] Usage: /leave");
        } else {
          handleLeaveCommand(ui, chatService);
        }
      } else if (cmd == "/status") {
        handleStatusCommand(arg, ui, discovery);
      } else if (cmd == "/help") {
        ui.printLine(buildHelpText());
      } else if (cmd == "/quit") {
        g_running.store(false);
        break;
      } else {
        ui.printLine("[!] Unknown command \"" + cmd +
                     "\". Type /help for available commands.");
      }
      continue;
    }

    // Ngược lại (không bắt đầu bằng '/') -> đây là tin nhắn chat gửi tới người đang chat cùng
    std::string sendErr;
    if (chatService.sendMessage(rawLine, sendErr)) {
      const std::string safeText = ChatService::sanitizeChatText(rawLine);
      ui.printSubmittedLine("[" + opts.name + "] " + safeText);
    } else {
      ui.printLine("[!] " + sendErr);
    }
  }

  // 7. Tắt toàn bộ các dịch vụ theo ĐÚNG THỨ TỰ hợp đồng để không bị treo luồng (deadlock):
  //    (1) Dừng UDP Discovery trước (kịp phát gói Offline báo cho các máy khác biết mình thoát).
  //    (2) Báo beginShutdown() cho Chat & File để ngắt các socket đang chờ đọc dữ liệu.
  //    (3) Dừng TcpAcceptor (join luồng lắng nghe và các luồng nhận kết nối đến).
  //    (4) Gọi stop() cho Chat & File (join các luồng kết nối gọi đi).
  discovery.stop();
  chatService.beginShutdown();
  fileService.beginShutdown();
  tcpAcceptor.stop();
  fallbackPortGuard.closeSocket();
  chatService.stop();
  fileService.stop();

  if (ui.isInteractive()) {
    std::cout << "\r\033[K[*] SockChat exited cleanly.\n" << std::flush;
  } else {
    std::cout << "[*] SockChat exited cleanly.\n" << std::flush;
  }
  return 0;
}
