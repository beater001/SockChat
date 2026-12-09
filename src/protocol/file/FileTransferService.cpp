#include "protocol/file/FileTransferService.hpp"
#include "protocol/TcpPacketIO.hpp"
#include "protocol/file/Crc32.hpp"
#include <filesystem>
#include <iomanip>
#include <sstream>

// TODO(Long): Implement FileTransferService (dedicated sender thread per transfer,
// CRC32 verification, downloads/ unique paths, .part cleanup on any failure).

FileTransferService::FileTransferService(FileTransferConfig config)
    : config_(std::move(config)) {
  if (config_.chunkSize == 0 || config_.chunkSize > MAX_FILE_CHUNK_SIZE) {
    config_.chunkSize = DEFAULT_FILE_CHUNK_SIZE;
  }
  if (config_.downloadsDir.empty()) {
    config_.downloadsDir = "downloads";
  }
}

FileTransferService::~FileTransferService() { stop(); }

void FileTransferService::setCallbacks(FileTransferCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  callbacks_ = std::move(callbacks);
}

bool FileTransferService::sendFileAsync(const PeerInfo &target,
                                        const std::string &rawPath,
                                        std::string &outError) {
  // TODO(Long):
  // 1. Validate target.ip and target.tcpPort != 0
  // 2. Check file exists, is_regular_file, get fileSize (0-byte files allowed!), test std::ifstream open
  // 3. Reap finished workers, generate transferId = nextTransferId_.fetch_add(1)
  // 4. Spawn WorkerSlot thread:
  //      - Open TcpSocket, registerActiveSocket, connectTo(SockAddr, config_.connectTimeoutMs)
  //      - Send FileMetaPacket
  //      - Invoke onSendStarted
  //      - Stream FileChunkPacket (config_.chunkSize), update Crc32, emit onSendProgress at 25/50/75%
  //      - Send FileEndPacket(transferId, sentTotal, crc.value())
  //      - Wait for FileAckPacket via recvPacket(..., config_.ackTimeoutMs)
  //      - Emit onSendCompleted or onSendFailed; unregisterActiveSocket
  (void)target;
  (void)rawPath;
  outError = "FileTransferService::sendFileAsync is not implemented yet.";
  return false;
}

void FileTransferService::handleAcceptedFileConnection(
    std::shared_ptr<TcpSocket> sock, const std::string &remoteIp,
    const FileMetaPacket &meta) {
  // TODO(Long):
  // 1. registerActiveSocket(sock)
  // 2. Compute safe name via sanitizeFileName(meta.fileName), create config_.downloadsDir,
  //    pick unique path (name (1).ext if exists), open <finalPath>.part binary trunc
  // 3. Loop recvPacket(*sock, header, payload, running_):
  //      - FileChunk: check transferId == meta.transferId, offset == receivedBytes,
  //        receivedBytes + data.size() <= meta.fileSize, write to .part, update Crc32
  //      - FileEnd: verify receivedBytes == meta.fileSize == end.totalBytes and
  //        crc.value() == end.crc32; close .part -> fs::rename(part, final) -> FileAck::Ok
  //      - FileCancel / disconnect / error: break with appropriate FileAckStatus
  // 4. On any non-Ok outcome: close stream and std::filesystem::remove(partPath, ec),
  //    send FileAckPacket (best effort), emit onReceiveFailed.
  // 5. On Ok: emit onFileReceived. Always unregisterActiveSocket(sock).
  (void)sock;
  (void)remoteIp;
  (void)meta;
}

void FileTransferService::beginShutdown() {
  running_.store(false);
  std::vector<std::shared_ptr<TcpSocket>> socks;
  {
    std::lock_guard<std::mutex> lock(activeSocksMutex_);
    socks = activeSocks_;
  }
  for (const auto &s : socks) {
    if (s)
      s->shutdownSocket();
  }
}

void FileTransferService::stop() {
  beginShutdown();
  // TODO(Long): Move workers_ out under workersMutex_ and join all threads.
}

std::string FileTransferService::sanitizeFileName(const std::string &raw) {
  // TODO(Long): Normalize '\\' -> '/', extract filename(), strip control chars / '|',
  // reject empty / "." / ".." -> fallback "received_file".
  (void)raw;
  return "received_file";
}

std::string FileTransferService::formatByteSize(std::uint64_t bytes) {
  std::ostringstream oss;
  if (bytes >= 1024ULL * 1024ULL) {
    oss << std::fixed << std::setprecision(1)
        << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << " MB";
  } else if (bytes >= 1024ULL) {
    oss << std::fixed << std::setprecision(1)
        << (static_cast<double>(bytes) / 1024.0) << " KB";
  } else {
    oss << bytes << " B";
  }
  return oss.str();
}

void FileTransferService::registerActiveSocket(
    const std::shared_ptr<TcpSocket> &sock) {
  std::lock_guard<std::mutex> lock(activeSocksMutex_);
  activeSocks_.push_back(sock);
}

void FileTransferService::unregisterActiveSocket(
    const std::shared_ptr<TcpSocket> &sock) {
  std::lock_guard<std::mutex> lock(activeSocksMutex_);
  for (auto it = activeSocks_.begin(); it != activeSocks_.end(); ++it) {
    if (*it == sock) {
      activeSocks_.erase(it);
      break;
    }
  }
}

void FileTransferService::reapFinishedWorkers() {
  // TODO(Long): Remove and join WorkerSlot entries where slot->done.load() == true.
}
