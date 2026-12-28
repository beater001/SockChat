#include "net/SockAddr.hpp"
#include "net/TcpSocket.hpp"
#include "platform/NetGuard.hpp"
#include "protocol/TcpPacketIO.hpp"
#include "protocol/file/Crc32.hpp"
#include "protocol/file/FilePacket.hpp"
#include "protocol/file/FileTransferService.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #cond    \
                << "\n";                                                       \
      return false;                                                            \
    }                                                                          \
  } while (false)

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const std::string &tag) {
    const auto tick =
        std::chrono::steady_clock::now().time_since_epoch().count();
    dir = fs::temp_directory_path() / (tag + "_" + std::to_string(tick));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

std::uint16_t getBoundPort(const TcpSocket &sock) {
  SockAddr bound;
  SockLen len = bound.getStorageSize();
  if (::getsockname(sock.nativeSocket(), bound.getPointerAddr(), &len) ==
      SOCK_ERROR) {
    return 0;
  }
  return bound.getPort();
}

template <typename Pred>
bool waitUntil(std::mutex &mtx, std::condition_variable &cv, int timeoutMs,
               Pred pred) {
  std::unique_lock<std::mutex> lock(mtx);
  return cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), pred);
}

bool writeBinaryFile(const fs::path &p, const std::vector<std::uint8_t> &data) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out.is_open())
    return false;
  if (!data.empty()) {
    out.write(reinterpret_cast<const char *>(data.data()),
              static_cast<std::streamsize>(data.size()));
  }
  out.close();
  return !out.fail();
}

bool readBinaryFile(const fs::path &p, std::vector<std::uint8_t> &outData) {
  std::ifstream in(p, std::ios::binary | std::ios::ate);
  if (!in.is_open())
    return false;
  const std::streamsize sz = in.tellg();
  if (sz < 0)
    return false;
  outData.resize(static_cast<std::size_t>(sz));
  in.seekg(0);
  if (sz > 0) {
    in.read(reinterpret_cast<char *>(outData.data()), sz);
    if (!in.good())
      return false;
  }
  return true;
}

bool hasAnyPartFile(const fs::path &dir) {
  std::error_code ec;
  if (!fs::exists(dir, ec))
    return false;
  for (const auto &entry : fs::directory_iterator(dir, ec)) {
    if (entry.path().extension() == ".part")
      return true;
  }
  return false;
}

// Reusable loopback TCP acceptor that mimics TcpAcceptor for FileTransfer tests.
class LoopbackFileServer {
public:
  explicit LoopbackFileServer(const fs::path &downloadsDir,
                              int receiveTimeoutMs = 30000)
      : service_(makeConfig(downloadsDir, receiveTimeoutMs)) {}

  ~LoopbackFileServer() { stop(); }

  bool start(FileTransferCallbacks callbacks) {
    service_.setCallbacks(std::move(callbacks));
    if (!listener_.createListener(0, 8))
      return false;
    port_ = getBoundPort(listener_);
    if (port_ == 0)
      return false;

    running_.store(true);
    acceptThread_ = std::thread(&LoopbackFileServer::acceptLoop, this);
    return true;
  }

  void beginShutdown() { service_.beginShutdown(); }

  void stop() {
    running_.store(false);
    listener_.shutdownSocket();
    if (acceptThread_.joinable())
      acceptThread_.join();
    listener_.closeSocket();
    for (auto &w : workers_) {
      if (w.joinable())
        w.join();
    }
    workers_.clear();
    service_.stop();
  }

  std::uint16_t port() const noexcept { return port_; }

private:
  static FileTransferConfig makeConfig(const fs::path &downloadsDir,
                                       int receiveTimeoutMs) {
    FileTransferConfig cfg;
    cfg.localPeerId = 200;
    cfg.localName = "Minh";
    cfg.downloadsDir = downloadsDir.string();
    cfg.receiveTimeoutMs = receiveTimeoutMs;
    return cfg;
  }

  void acceptLoop() {
    while (running_.load()) {
      if (listener_.waitReadable(100) <= 0)
        continue;
      SockAddr peerAddr;
      TcpSocket client = listener_.acceptClient(peerAddr);
      if (!client.isValid())
        continue;

      auto sockPtr = std::make_shared<TcpSocket>(std::move(client));
      const std::string ip = peerAddr.getIp();
      workers_.emplace_back([this, sockPtr, ip]() {
        PacketHeader hdr;
        std::vector<std::uint8_t> payload;
        if (recvPacket(*sockPtr, hdr, payload, running_, 5000) ==
                RecvPacketStatus::Ok &&
            hdr.type == PacketType::FileMeta) {
          ByteRead in(payload);
          FileMetaPacket meta;
          if (meta.decodePayload(in)) {
            service_.handleAcceptedFileConnection(sockPtr, ip, meta);
          }
        }
      });
    }
  }

  FileTransferService service_;
  TcpSocket listener_;
  std::uint16_t port_ = 0;
  std::atomic<bool> running_{false};
  std::thread acceptThread_;
  std::vector<std::thread> workers_;
};

bool openRawTransfer(TcpSocket &sock, std::uint16_t port,
                     std::uint64_t transferId, std::uint64_t fileSize,
                     const std::string &senderName,
                     const std::string &fileName) {
  if (!sock.connectTo(SockAddr::loopback(port), 2000))
    return false;
  FileMetaPacket meta;
  meta.transferId = transferId;
  meta.fileSize = fileSize;
  meta.senderPeerId = 1;
  meta.senderName = senderName;
  meta.fileName = fileName;
  return sendPacket(sock, meta);
}

bool sendRawChunk(const TcpSocket &sock, std::uint64_t transferId,
                  std::uint64_t offset, const std::vector<std::uint8_t> &bytes) {
  FileChunkPacket chunk;
  chunk.transferId = transferId;
  chunk.offset = offset;
  chunk.data = bytes;
  return sendPacket(sock, chunk);
}

bool readFileAck(const TcpSocket &sock, const std::atomic<bool> &running,
                 FileAckStatus &outStatus) {
  PacketHeader hdr;
  std::vector<std::uint8_t> payload;
  if (recvPacket(sock, hdr, payload, running, 3000) != RecvPacketStatus::Ok ||
      hdr.type != PacketType::FileAck) {
    return false;
  }
  ByteRead in(payload);
  FileAckPacket ack;
  if (!ack.decodePayload(in))
    return false;
  outStatus = ack.status;
  return true;
}

bool testCrc32AndHelpers() {
  Crc32 crc;
  CHECK(crc.value() == 0x00000000u);
  const char *vec = "123456789";
  crc.update(vec, 9);
  CHECK(crc.value() == 0xCBF43926u);

  Crc32 split;
  split.update(vec, 4);
  split.update(vec + 4, 5);
  CHECK(split.value() == 0xCBF43926u);

  split.reset();
  CHECK(split.value() == 0x00000000u);

  CHECK(FileTransferService::sanitizeFileName("../../etc/passwd") == "passwd");
  CHECK(FileTransferService::sanitizeFileName("C:\\Users\\Quan\\slides|1.pdf") ==
        "slides_1.pdf");
  CHECK(FileTransferService::sanitizeFileName("..") == "received_file");
  CHECK(FileTransferService::sanitizeFileName("") == "received_file");
  CHECK(FileTransferService::sanitizeFileName("a\nb\x07:c.txt") == "ab_c.txt");
  CHECK(FileTransferService::sanitizeFileName(std::string(600, 'a')) ==
        std::string(200, 'a'));

  CHECK(FileTransferService::formatByteSize(0) == "0 B");
  CHECK(FileTransferService::formatByteSize(512) == "512 B");
  CHECK(FileTransferService::formatByteSize(1024) == "1.0 KB");
  CHECK(FileTransferService::formatByteSize(1536 * 1024) == "1.5 MB");

  std::cout << "[PASS] testCrc32AndHelpers\n";
  return true;
}

bool testFilePacketsRoundTripAndValidation() {
  // 1. FileMetaPacket
  {
    FileMetaPacket meta;
    meta.transferId = 0x1122334455667788ull;
    meta.fileSize = 5ULL * 1024ULL * 1024ULL * 1024ULL; // > 4 GB
    meta.senderPeerId = 42;
    meta.senderName = "Long";
    meta.fileName = "slides.pdf";

    std::vector<std::uint8_t> wire;
    CHECK(meta.serializeTo(wire));

    ByteRead in(wire);
    PacketHeader hdr;
    CHECK(Packet::decodeHeader(in, hdr));
    CHECK(hdr.type == PacketType::FileMeta);
    CHECK(in.remaining() == hdr.payloadLength);

    FileMetaPacket decoded;
    CHECK(decoded.decodePayload(in));
    CHECK(decoded.transferId == meta.transferId);
    CHECK(decoded.fileSize == meta.fileSize);
    CHECK(decoded.senderPeerId == 42);
    CHECK(decoded.senderName == "Long");
    CHECK(decoded.fileName == "slides.pdf");

    meta.transferId = 0;
    CHECK(meta.serializeTo(wire));
    ByteRead inZero(wire);
    CHECK(Packet::decodeHeader(inZero, hdr));
    CHECK(!decoded.decodePayload(inZero));

    meta.transferId = 1;
    meta.fileName.clear();
    CHECK(meta.serializeTo(wire));
    ByteRead inEmptyName(wire);
    CHECK(Packet::decodeHeader(inEmptyName, hdr));
    CHECK(!decoded.decodePayload(inEmptyName));
  }

  // 2. FileChunkPacket + OOM guard
  {
    FileChunkPacket chunk;
    chunk.transferId = 99;
    chunk.offset = 32768;
    chunk.data = {0x10, 0x20, 0x30, 0x40};

    std::vector<std::uint8_t> wire;
    CHECK(chunk.serializeTo(wire));

    ByteRead in(wire);
    PacketHeader hdr;
    CHECK(Packet::decodeHeader(in, hdr));
    CHECK(hdr.type == PacketType::FileChunk);

    FileChunkPacket decoded;
    CHECK(decoded.decodePayload(in));
    CHECK(decoded.transferId == 99);
    CHECK(decoded.offset == 32768);
    CHECK(decoded.data == chunk.data);

    ByteWrite badPayload;
    badPayload.writeU64(1);
    badPayload.writeU64(0);
    badPayload.writeU32(static_cast<std::uint32_t>(MAX_FILE_CHUNK_SIZE + 1));
    ByteRead badIn(badPayload.buffer());
    CHECK(!decoded.decodePayload(badIn));
  }

  // 3. FileEndPacket & FileCancelPacket
  {
    FileEndPacket endPkt;
    endPkt.transferId = 7;
    endPkt.totalBytes = 1234567;
    endPkt.crc32 = 0xDEADBEEFu;

    std::vector<std::uint8_t> wire;
    CHECK(endPkt.serializeTo(wire));
    ByteRead in(wire);
    PacketHeader hdr;
    CHECK(Packet::decodeHeader(in, hdr));
    CHECK(hdr.type == PacketType::FileEnd);

    FileEndPacket decodedEnd;
    CHECK(decodedEnd.decodePayload(in));
    CHECK(decodedEnd.transferId == 7);
    CHECK(decodedEnd.totalBytes == 1234567);
    CHECK(decodedEnd.crc32 == 0xDEADBEEFu);

    FileCancelPacket cancelPkt;
    cancelPkt.transferId = 8;
    CHECK(cancelPkt.serializeTo(wire));
    ByteRead cancelIn(wire);
    CHECK(Packet::decodeHeader(cancelIn, hdr));
    CHECK(hdr.type == PacketType::FileCancel);

    FileCancelPacket decodedCancel;
    CHECK(decodedCancel.decodePayload(cancelIn));
    CHECK(decodedCancel.transferId == 8);
  }

  // 4. FileAckPacket + invalid status check
  {
    FileAckPacket ack;
    ack.transferId = 55;
    ack.status = FileAckStatus::CrcMismatch;
    ack.message = "CRC failed";

    std::vector<std::uint8_t> wire;
    CHECK(ack.serializeTo(wire));
    ByteRead in(wire);
    PacketHeader hdr;
    CHECK(Packet::decodeHeader(in, hdr));
    CHECK(hdr.type == PacketType::FileAck);

    FileAckPacket decodedAck;
    CHECK(decodedAck.decodePayload(in));
    CHECK(decodedAck.transferId == 55);
    CHECK(decodedAck.status == FileAckStatus::CrcMismatch);
    CHECK(decodedAck.message == "CRC failed");

    ByteWrite badAck;
    badAck.writeU64(55);
    badAck.writeU8(0x99);
    badAck.writeString("bad");
    ByteRead badAckIn(badAck.buffer());
    CHECK(!decodedAck.decodePayload(badAckIn));
  }

  std::cout << "[PASS] testFilePacketsRoundTripAndValidation\n";
  return true;
}

bool testSendFileValidationGuards() {
  TempDirGuard tmp("sockchat_ft_guards");

  FileTransferConfig cfg;
  cfg.localPeerId = 100;
  cfg.localName = "Sender";
  cfg.downloadsDir = (tmp.dir / "dl").string();
  FileTransferService svc(cfg);

  PeerInfo validPeer;
  validPeer.peerId = 200;
  validPeer.name = "Receiver";
  validPeer.ip = "127.0.0.1";
  validPeer.tcpPort = 5001;

  std::string err;
  CHECK(!svc.sendFileAsync(validPeer, (tmp.dir / "missing.txt").string(), err));
  CHECK(!err.empty());

  CHECK(!svc.sendFileAsync(validPeer, tmp.dir.string(), err));
  CHECK(!err.empty());

  const fs::path dummyFile = tmp.dir / "ok.txt";
  CHECK(writeBinaryFile(dummyFile, {'h', 'i'}));

  PeerInfo badPeer;
  CHECK(!svc.sendFileAsync(badPeer, dummyFile.string(), err));
  CHECK(!err.empty());

  std::cout << "[PASS] testSendFileValidationGuards\n";
  return true;
}

bool testEndToEndZeroByteMultiChunkAndDuplicates() {
  TempDirGuard tmp("sockchat_ft_e2e");
  const fs::path srcDir = tmp.dir / "src";
  const fs::path dlDir = tmp.dir / "downloads";
  std::error_code ec;
  fs::create_directories(srcDir, ec);

  const fs::path emptyPath = srcDir / "empty.bin";
  CHECK(writeBinaryFile(emptyPath, {}));

  std::vector<std::uint8_t> largeBytes(600u * 1024u);
  for (std::size_t i = 0; i < largeBytes.size(); ++i) {
    largeBytes[i] = static_cast<std::uint8_t>((i * 131u + 17u) & 0xFFu);
  }
  const fs::path largePath = srcDir / "big_payload.bin";
  CHECK(writeBinaryFile(largePath, largeBytes));

  const std::vector<std::uint8_t> reportBytes = {'r', 'e', 'p', 'o', 'r', 't'};
  const fs::path reportPath = srcDir / "report.txt";
  CHECK(writeBinaryFile(reportPath, reportBytes));

  std::mutex mtx;
  std::condition_variable cv;
  int sendCompletedCount = 0;
  int sendFailedCount = 0;
  int recvCompletedCount = 0;
  int recvFailedCount = 0;
  std::vector<int> progressMarks;
  std::vector<int> smallProgressMarks;

  LoopbackFileServer server(dlDir);
  CHECK(server.start({
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      [&](std::uint64_t, const std::string &, const std::string &,
          std::uint64_t) {
        std::lock_guard<std::mutex> lock(mtx);
        ++recvCompletedCount;
        cv.notify_all();
      },
      [&](std::uint64_t, const std::string &, const std::string &) {
        std::lock_guard<std::mutex> lock(mtx);
        ++recvFailedCount;
        cv.notify_all();
      },
  }));

  FileTransferConfig txCfg;
  txCfg.localPeerId = 100;
  txCfg.localName = "Quan";
  txCfg.downloadsDir = (tmp.dir / "tx_dl").string();
  FileTransferService txSvc(txCfg);
  txSvc.setCallbacks({
      nullptr,
      [&](std::uint64_t, const std::string &name, std::uint64_t,
          std::uint64_t, int pct) {
        std::lock_guard<std::mutex> lock(mtx);
        if (name == "big_payload.bin") {
          progressMarks.push_back(pct);
        } else if (name == "report.txt") {
          smallProgressMarks.push_back(pct);
        }
      },
      [&](std::uint64_t, const std::string &, std::uint64_t) {
        std::lock_guard<std::mutex> lock(mtx);
        ++sendCompletedCount;
        cv.notify_all();
      },
      [&](std::uint64_t, const std::string &, const std::string &) {
        std::lock_guard<std::mutex> lock(mtx);
        ++sendFailedCount;
        cv.notify_all();
      },
      nullptr,
      nullptr,
  });

  PeerInfo target;
  target.peerId = 200;
  target.name = "Minh";
  target.ip = "127.0.0.1";
  target.tcpPort = server.port();

  std::string err;
  CHECK(txSvc.sendFileAsync(target, emptyPath.string(), err));
  CHECK(txSvc.sendFileAsync(target, largePath.string(), err));
  CHECK(txSvc.sendFileAsync(target, reportPath.string(), err));
  CHECK(txSvc.sendFileAsync(target, reportPath.string(), err));

  CHECK(waitUntil(mtx, cv, 10000, [&] {
    return (sendCompletedCount == 4 && recvCompletedCount == 4) ||
           sendFailedCount > 0 || recvFailedCount > 0;
  }));
  CHECK(sendFailedCount == 0);
  CHECK(recvFailedCount == 0);
  CHECK(progressMarks == (std::vector<int>{25, 50, 75}));
  CHECK(smallProgressMarks.empty());
  CHECK(!hasAnyPartFile(dlDir));

  std::vector<std::uint8_t> got;
  CHECK(readBinaryFile(dlDir / "empty.bin", got) && got.empty());
  CHECK(readBinaryFile(dlDir / "big_payload.bin", got) && got == largeBytes);
  CHECK(readBinaryFile(dlDir / "report.txt", got) && got == reportBytes);
  CHECK(readBinaryFile(dlDir / "report (1).txt", got) && got == reportBytes);

  txSvc.stop();

  // Intermediate chunk crossing multiple 25% steps must emit only the highest
  // milestone reached (< 100%) instead of bursting earlier steps at once.
  {
    const fs::path jumpPath = srcDir / "jump.bin";
    CHECK(writeBinaryFile(jumpPath, std::vector<std::uint8_t>(100, 0x42)));

    FileTransferConfig jumpCfg = txCfg;
    jumpCfg.chunkSize = 60;
    FileTransferService jumpTxSvc(jumpCfg);
    std::vector<int> jumpMarks;
    int jumpCompleted = 0;
    int jumpFailed = 0;
    jumpTxSvc.setCallbacks({
        nullptr,
        [&](std::uint64_t, const std::string &, std::uint64_t, std::uint64_t,
            int pct) {
          std::lock_guard<std::mutex> lock(mtx);
          jumpMarks.push_back(pct);
        },
        [&](std::uint64_t, const std::string &, std::uint64_t) {
          std::lock_guard<std::mutex> lock(mtx);
          ++jumpCompleted;
          cv.notify_all();
        },
        [&](std::uint64_t, const std::string &, const std::string &) {
          std::lock_guard<std::mutex> lock(mtx);
          ++jumpFailed;
          cv.notify_all();
        },
        nullptr,
        nullptr,
    });

    CHECK(jumpTxSvc.sendFileAsync(target, jumpPath.string(), err));
    CHECK(waitUntil(mtx, cv, 5000, [&] {
      return (jumpCompleted == 1 && recvCompletedCount == 5) ||
             jumpFailed > 0 || recvFailedCount > 0;
    }));
    CHECK(jumpFailed == 0);
    CHECK(recvFailedCount == 0);
    CHECK(jumpMarks == (std::vector<int>{50}));
    jumpTxSvc.stop();
  }

  server.stop();

  std::cout << "[PASS] testEndToEndZeroByteMultiChunkAndDuplicates\n";
  return true;
}

bool testSenderFailurePaths() {
  TempDirGuard tmp("sockchat_ft_send_fail");
  const fs::path filePath = tmp.dir / "payload.txt";
  CHECK(writeBinaryFile(filePath, {'h', 'i'}));

  FileTransferConfig cfg;
  cfg.localPeerId = 100;
  cfg.localName = "Sender";
  cfg.downloadsDir = (tmp.dir / "dl").string();

  PeerInfo target;
  target.peerId = 200;
  target.ip = "127.0.0.1";

  // 1. Connection refused must surface asynchronously via onSendFailed.
  {
    std::uint16_t deadPort = 0;
    {
      TcpSocket probe;
      CHECK(probe.createListener(0, 1));
      deadPort = getBoundPort(probe);
      CHECK(deadPort != 0);
    }

    FileTransferService svc(cfg);
    std::mutex mtx;
    std::condition_variable cv;
    int failedCount = 0;
    std::string reason;
    svc.setCallbacks({
        nullptr,
        nullptr,
        nullptr,
        [&](std::uint64_t, const std::string &, const std::string &why) {
          std::lock_guard<std::mutex> lock(mtx);
          ++failedCount;
          reason = why;
          cv.notify_all();
        },
        nullptr,
        nullptr,
    });

    target.tcpPort = deadPort;
    std::string err;
    CHECK(svc.sendFileAsync(target, filePath.string(), err));
    CHECK(waitUntil(mtx, cv, 5000, [&] { return failedCount == 1; }));
    CHECK(!reason.empty());
    svc.stop();
  }

  // 2. A receiver error message containing terminal escapes must be sanitized.
  {
    TcpSocket listener;
    CHECK(listener.createListener(0, 1));
    const std::uint16_t port = getBoundPort(listener);
    CHECK(port != 0);

    std::atomic<bool> serverRunning{true};
    std::thread server([&] {
      SockAddr peer;
      TcpSocket sock = listener.acceptClient(peer);
      if (!sock.isValid())
        return;

      PacketHeader hdr;
      std::vector<std::uint8_t> payload;
      std::uint64_t transferId = 0;
      while (recvPacket(sock, hdr, payload, serverRunning, 5000) ==
             RecvPacketStatus::Ok) {
        if (hdr.type == PacketType::FileMeta) {
          ByteRead in(payload);
          FileMetaPacket meta;
          if (meta.decodePayload(in))
            transferId = meta.transferId;
        } else if (hdr.type == PacketType::FileEnd) {
          break;
        }
      }

      if (transferId != 0) {
        FileAckPacket ack;
        ack.transferId = transferId;
        ack.status = FileAckStatus::IoError;
        ack.message = "\x1b[31mremote boom\x1b[0m";
        if (!sendPacket(sock, ack))
          std::cerr << "[WARN] test receiver failed to send FileAck\n";
      }
      sock.closeSocket();
    });

    FileTransferService svc(cfg);
    std::mutex mtx;
    std::condition_variable cv;
    int failedCount = 0;
    std::string reason;
    svc.setCallbacks({
        nullptr,
        nullptr,
        nullptr,
        [&](std::uint64_t, const std::string &, const std::string &why) {
          std::lock_guard<std::mutex> lock(mtx);
          ++failedCount;
          reason = why;
          cv.notify_all();
        },
        nullptr,
        nullptr,
    });

    target.tcpPort = port;
    std::string err;
    CHECK(svc.sendFileAsync(target, filePath.string(), err));
    CHECK(waitUntil(mtx, cv, 5000, [&] { return failedCount == 1; }));

    serverRunning.store(false);
    server.join();
    listener.closeSocket();
    svc.stop();

    CHECK(reason == "remote boom");
  }

  std::cout << "[PASS] testSenderFailurePaths\n";
  return true;
}

bool testReceiveTimeoutAndPartialFrame() {
  TempDirGuard tmp("sockchat_ft_timeout");
  const fs::path dlDir = tmp.dir / "downloads";

  std::mutex mtx;
  std::condition_variable cv;
  int failedCount = 0;

  LoopbackFileServer server(dlDir, 400);
  CHECK(server.start({
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      [&](std::uint64_t, const std::string &, const std::string &) {
        std::lock_guard<std::mutex> lock(mtx);
        ++failedCount;
        cv.notify_all();
      },
  }));

  std::atomic<bool> ioRunning{true};

  // Case 1: FileMeta followed by silence must not block forever.
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, server.port(), 301, 1000, "Staller",
                          "silent.bin"));
    FileAckStatus st = FileAckStatus::Ok;
    CHECK(readFileAck(sock, ioRunning, st));
    CHECK(st == FileAckStatus::IoError);
    CHECK(!fs::exists(dlDir / "silent.bin.part"));
  }

  // Case 2: a partial header followed by peer close must fail cleanly and clean .part.
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, server.port(), 302, 1000, "Staller",
                          "partial.bin"));
    const std::uint8_t partial[] = {'S', 'C', 0x01, 0x21, 0x00};
    CHECK(sock.sendAll(partial, sizeof(partial)));
    sock.closeSocket();
  }

  CHECK(waitUntil(mtx, cv, 5000, [&] { return failedCount == 2; }));
  CHECK(!fs::exists(dlDir / "partial.bin"));
  CHECK(!hasAnyPartFile(dlDir));

  server.stop();
  std::cout << "[PASS] testReceiveTimeoutAndPartialFrame\n";
  return true;
}

bool testFailureCasesCleanUpPartFiles() {
  TempDirGuard tmp("sockchat_ft_fail");
  const fs::path dlDir = tmp.dir / "downloads";

  std::mutex mtx;
  std::condition_variable cv;
  int failedCount = 0;
  int receivedCount = 0;

  LoopbackFileServer server(dlDir);
  CHECK(server.start({
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      [&](std::uint64_t, const std::string &, const std::string &,
          std::uint64_t) {
        std::lock_guard<std::mutex> lock(mtx);
        ++receivedCount;
        cv.notify_all();
      },
      [&](std::uint64_t, const std::string &, const std::string &) {
        std::lock_guard<std::mutex> lock(mtx);
        ++failedCount;
        cv.notify_all();
      },
  }));

  std::atomic<bool> ioRunning{true};
  const std::uint16_t port = server.port();

  // Case 1: Abrupt disconnect after partial chunk
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, port, 101, 50000, "Attacker", "abrupt.bin"));
    CHECK(sendRawChunk(sock, 101, 0, std::vector<std::uint8_t>(4096, 0xAA)));
    sock.closeSocket();
  }

  // Case 2: Explicit FileCancel -> Cancelled ACK
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, port, 102, 50000, "Quan", "cancelled.bin"));
    CHECK(sendRawChunk(sock, 102, 0, std::vector<std::uint8_t>(1024, 0xBB)));

    FileCancelPacket cancel;
    cancel.transferId = 102;
    CHECK(sendPacket(sock, cancel));

    FileAckStatus st = FileAckStatus::Ok;
    CHECK(readFileAck(sock, ioRunning, st));
    CHECK(st == FileAckStatus::Cancelled);
  }

  // Case 3: CRC32 mismatch -> CrcMismatch ACK
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, port, 103, 64, "Quan", "corrupt.bin"));
    CHECK(sendRawChunk(sock, 103, 0, std::vector<std::uint8_t>(64, 0xCC)));

    FileEndPacket endPkt;
    endPkt.transferId = 103;
    endPkt.totalBytes = 64;
    endPkt.crc32 = 0x12345678u;
    CHECK(sendPacket(sock, endPkt));

    FileAckStatus st = FileAckStatus::Ok;
    CHECK(readFileAck(sock, ioRunning, st));
    CHECK(st == FileAckStatus::CrcMismatch);
  }

  // Case 4: SizeMismatch on FileEnd (fewer bytes than FileMeta)
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, port, 104, 100, "Quan", "short_end.bin"));
    const std::vector<std::uint8_t> data(50, 0xDD);
    CHECK(sendRawChunk(sock, 104, 0, data));

    Crc32 crc;
    crc.update(data.data(), data.size());
    FileEndPacket endPkt;
    endPkt.transferId = 104;
    endPkt.totalBytes = 50;
    endPkt.crc32 = crc.value();
    CHECK(sendPacket(sock, endPkt));

    FileAckStatus st = FileAckStatus::Ok;
    CHECK(readFileAck(sock, ioRunning, st));
    CHECK(st == FileAckStatus::SizeMismatch);
  }

  // Case 5: Non-sequential chunk offset -> SizeMismatch ACK
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, port, 105, 100, "Quan", "bad_offset.bin"));
    CHECK(sendRawChunk(sock, 105, 10, std::vector<std::uint8_t>(20, 0xEE)));

    FileAckStatus st = FileAckStatus::Ok;
    CHECK(readFileAck(sock, ioRunning, st));
    CHECK(st == FileAckStatus::SizeMismatch);
  }

  CHECK(waitUntil(mtx, cv, 5000, [&] { return failedCount == 5; }));
  CHECK(receivedCount == 0);
  CHECK(!fs::exists(dlDir / "abrupt.bin"));
  CHECK(!fs::exists(dlDir / "cancelled.bin"));
  CHECK(!fs::exists(dlDir / "corrupt.bin"));
  CHECK(!fs::exists(dlDir / "short_end.bin"));
  CHECK(!fs::exists(dlDir / "bad_offset.bin"));
  CHECK(!hasAnyPartFile(dlDir));

  server.stop();
  std::cout << "[PASS] testFailureCasesCleanUpPartFiles\n";
  return true;
}

bool testPathTraversalSanitizationAndShutdownCleanup() {
  TempDirGuard tmp("sockchat_ft_sec");
  const fs::path dlDir = tmp.dir / "downloads";

  std::mutex mtx;
  std::condition_variable cv;
  int receivedCount = 0;
  int failedCount = 0;
  std::string capturedSender;

  LoopbackFileServer server(dlDir);
  CHECK(server.start({
      nullptr,
      nullptr,
      nullptr,
      nullptr,
      [&](std::uint64_t, const std::string &sender, const std::string &,
          std::uint64_t) {
        std::lock_guard<std::mutex> lock(mtx);
        capturedSender = sender;
        ++receivedCount;
        cv.notify_all();
      },
      [&](std::uint64_t, const std::string &, const std::string &) {
        std::lock_guard<std::mutex> lock(mtx);
        ++failedCount;
        cv.notify_all();
      },
  }));

  std::atomic<bool> ioRunning{true};
  const std::uint16_t port = server.port();

  // 1. Path traversal + ANSI escape sequence in senderName
  {
    TcpSocket sock;
    CHECK(openRawTransfer(sock, port, 201, 5, "\033[31mEvil\nSender",
                          "../../escape_attempt.txt"));
    const std::vector<std::uint8_t> bytes = {'h', 'e', 'l', 'l', 'o'};
    CHECK(sendRawChunk(sock, 201, 0, bytes));

    Crc32 crc;
    crc.update(bytes.data(), bytes.size());
    FileEndPacket endPkt;
    endPkt.transferId = 201;
    endPkt.totalBytes = 5;
    endPkt.crc32 = crc.value();
    CHECK(sendPacket(sock, endPkt));

    FileAckStatus st = FileAckStatus::IoError;
    CHECK(readFileAck(sock, ioRunning, st));
    CHECK(st == FileAckStatus::Ok);
  }

  CHECK(waitUntil(mtx, cv, 3000, [&] { return receivedCount == 1; }));
  CHECK(capturedSender == "EvilSender");
  CHECK(fs::exists(dlDir / "escape_attempt.txt"));
  CHECK(!fs::exists(tmp.dir / "escape_attempt.txt"));
  CHECK(!fs::exists(tmp.dir.parent_path() / "escape_attempt.txt"));

  // 2. In-flight transfer cancelled cleanly by beginShutdown()
  TcpSocket stalledSender;
  CHECK(openRawTransfer(stalledSender, port, 202, 100000, "Staller",
                        "inflight.bin"));
  CHECK(sendRawChunk(stalledSender, 202, 0,
                     std::vector<std::uint8_t>(1024, 0x55)));

  const fs::path expectedPart = dlDir / "inflight.bin.part";
  for (int i = 0; i < 50 && !fs::exists(expectedPart); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  CHECK(fs::exists(expectedPart));

  server.beginShutdown();
  CHECK(waitUntil(mtx, cv, 3000, [&] { return failedCount == 1; }));
  CHECK(!fs::exists(dlDir / "inflight.bin"));
  CHECK(!fs::exists(expectedPart));
  CHECK(!hasAnyPartFile(dlDir));

  stalledSender.closeSocket();
  server.stop();

  std::cout << "[PASS] testPathTraversalSanitizationAndShutdownCleanup\n";
  return true;
}

bool testStopCancelsInFlightSend() {
  TempDirGuard tmp("sockchat_ft_stop_send");
  const fs::path filePath = tmp.dir / "stalled.bin";
  CHECK(writeBinaryFile(filePath, std::vector<std::uint8_t>(64, 0x2A)));

  TcpSocket listener;
  CHECK(listener.createListener(0, 1));
  const std::uint16_t port = getBoundPort(listener);
  CHECK(port != 0);

  std::mutex mtx;
  std::condition_variable cv;
  std::atomic<bool> serverRunning{true};
  bool peerGotEnd = false;
  bool allowServerExit = false;

  std::thread server([&] {
    SockAddr peer;
    TcpSocket sock = listener.acceptClient(peer);
    if (!sock.isValid())
      return;

    PacketHeader hdr;
    std::vector<std::uint8_t> payload;
    while (recvPacket(sock, hdr, payload, serverRunning, 5000) ==
           RecvPacketStatus::Ok) {
      if (hdr.type == PacketType::FileEnd) {
        std::lock_guard<std::mutex> lock(mtx);
        peerGotEnd = true;
        cv.notify_all();
        break;
      }
    }

    // Hold connection open without sending FileAck until test releases us.
    {
      std::unique_lock<std::mutex> lock(mtx);
      cv.wait_for(lock, std::chrono::milliseconds(5000),
                  [&] { return allowServerExit; });
    }
    sock.closeSocket();
  });

  FileTransferConfig cfg;
  cfg.localPeerId = 100;
  cfg.localName = "Sender";
  cfg.downloadsDir = (tmp.dir / "dl").string();
  cfg.ackTimeoutMs = 8000;

  FileTransferService svc(cfg);
  bool started = false;
  int completedCount = 0;
  int failedCount = 0;
  std::string failReason;
  svc.setCallbacks({
      [&](std::uint64_t, const std::string &, std::uint64_t) {
        std::lock_guard<std::mutex> lock(mtx);
        started = true;
        cv.notify_all();
      },
      nullptr,
      [&](std::uint64_t, const std::string &, std::uint64_t) {
        std::lock_guard<std::mutex> lock(mtx);
        ++completedCount;
        cv.notify_all();
      },
      [&](std::uint64_t, const std::string &, const std::string &why) {
        std::lock_guard<std::mutex> lock(mtx);
        ++failedCount;
        failReason = why;
        cv.notify_all();
      },
      nullptr,
      nullptr,
  });

  PeerInfo target;
  target.peerId = 200;
  target.ip = "127.0.0.1";
  target.tcpPort = port;

  std::string err;
  CHECK(svc.sendFileAsync(target, filePath.string(), err));
  CHECK(waitUntil(mtx, cv, 5000, [&] { return started && peerGotEnd; }));

  const auto t0 = std::chrono::steady_clock::now();
  svc.stop();
  const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();

  {
    std::lock_guard<std::mutex> lock(mtx);
    allowServerExit = true;
  }
  serverRunning.store(false);
  cv.notify_all();
  server.join();
  listener.closeSocket();

  CHECK(elapsedMs < 2000);
  CHECK(completedCount == 0);
  CHECK(failedCount == 1);
  CHECK(!failReason.empty());
  CHECK(!svc.sendFileAsync(target, filePath.string(), err));

  std::cout << "[PASS] testStopCancelsInFlightSend\n";
  return true;
}

bool testSanitizeFileNameEdgeCases() {
  const std::string dotOverflow = std::string("..") + std::string(210, static_cast<char>(0x80));
  CHECK(FileTransferService::sanitizeFileName(dotOverflow) == "received_file");
  CHECK(FileTransferService::sanitizeFileName("...  ") == "received_file");
  CHECK(FileTransferService::sanitizeFileName("CON") == "_CON");
  CHECK(FileTransferService::sanitizeFileName("nul.txt") == "_nul.txt");
  CHECK(FileTransferService::sanitizeFileName("COM1.log") == "_COM1.log");
  CHECK(FileTransferService::sanitizeFileName("report.pdf. ") == "report.pdf");
  std::cout << "[PASS] testSanitizeFileNameEdgeCases\n";
  return true;
}

} // namespace

int main() {
  NetGuard netGuard;
  if (!netGuard.ok) {
    std::cerr << "[FAIL] netInit() failed\n";
    return 1;
  }

  if (!testCrc32AndHelpers())
    return 1;
  if (!testFilePacketsRoundTripAndValidation())
    return 1;
  if (!testSendFileValidationGuards())
    return 1;
  if (!testSenderFailurePaths())
    return 1;
  if (!testEndToEndZeroByteMultiChunkAndDuplicates())
    return 1;
  if (!testReceiveTimeoutAndPartialFrame())
    return 1;
  if (!testFailureCasesCleanUpPartFiles())
    return 1;
  if (!testPathTraversalSanitizationAndShutdownCleanup())
    return 1;
  if (!testStopCancelsInFlightSend())
    return 1;
  if (!testSanitizeFileNameEdgeCases())
    return 1;

  std::cout << "All FileTransfer tests passed!\n";
  return 0;
}
