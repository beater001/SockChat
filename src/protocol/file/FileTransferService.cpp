#include "protocol/file/FileTransferService.hpp"
#include "net/SockAddr.hpp"
#include "protocol/TcpPacketIO.hpp"
#include "protocol/file/Crc32.hpp"
#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

namespace fs = std::filesystem;

namespace {

// Common filesystems limit one path component to 255 bytes. Leave room for a
// " (NNNN)" duplicate suffix and the ".part" suffix used while downloading.
constexpr std::size_t MAX_LOCAL_FILE_NAME_LENGTH = 200;

struct ReservedPart {
  fs::path finalPath;
  fs::path partPath;
  std::ofstream out;
};

void removePartFile(std::ofstream &out, const fs::path &partPath) {
  if (out.is_open())
    out.close();
  std::error_code ec;
  fs::remove(partPath, ec);
}

std::string clampUtf8Bytes(const std::string &value, std::size_t maxBytes) {
  if (value.size() <= maxBytes)
    return value;
  std::size_t cut = maxBytes;
  while (cut > 0 &&
         (static_cast<unsigned char>(value[cut]) & 0xC0u) == 0x80u) {
    --cut;
  }
  return value.substr(0, cut);
}

std::string clampLocalFileName(const std::string &name,
                               std::size_t maxBytes) {
  if (name.size() <= maxBytes)
    return name;
  const fs::path path(name);
  std::string ext = path.extension().string();
  if (ext.size() + 1 > maxBytes)
    ext.clear();
  const std::string stem =
      clampUtf8Bytes(path.stem().string(), maxBytes - ext.size());
  if (stem.empty())
    return clampUtf8Bytes(name, maxBytes);
  return stem + ext;
}

// Strips terminal escape sequences and control characters, then clamps to
// maxBytes without splitting a UTF-8 codepoint.
std::string sanitizeDisplayText(const std::string &raw,
                                std::size_t maxBytes) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    const auto ch = static_cast<unsigned char>(raw[i]);
    if (ch == 0x1Bu && i + 1 < raw.size() && raw[i + 1] == '[') {
      i += 2;
      while (i < raw.size() &&
             (static_cast<unsigned char>(raw[i]) < 0x40u ||
              static_cast<unsigned char>(raw[i]) > 0x7Eu)) {
        ++i;
      }
      continue;
    }
    if (ch < 32u || ch == 127u)
      continue;
    out.push_back(static_cast<char>(ch));
  }
  return clampUtf8Bytes(out, maxBytes);
}

std::string sanitizeSenderLabel(const std::string &raw,
                                const std::string &fallbackIp) {
  const std::string out = sanitizeDisplayText(raw, DISCOVERY_NAME_SIZE);
  if (!out.empty())
    return out;
  return fallbackIp.empty() ? "Peer" : fallbackIp;
}

bool reserveDownloadPaths(const fs::path &dir, const std::string &cleanName,
                          std::uint64_t expectedBytes, std::mutex &mtx,
                          ReservedPart &outPart, std::string &outError) {
  std::lock_guard<std::mutex> lock(mtx);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    outError = "Cannot create downloads directory: " + ec.message();
    return false;
  }

  const fs::space_info space = fs::space(dir, ec);
  if (!ec && expectedBytes > static_cast<std::uintmax_t>(space.available)) {
    outError = "Not enough disk space for incoming file.";
    return false;
  }

  const fs::path base = dir / cleanName;
  const std::string stem = base.stem().string();
  const std::string ext = base.extension().string();
  for (int i = 0; i < 10000; ++i) {
    const fs::path candidate =
        (i == 0) ? base : (dir / (stem + " (" + std::to_string(i) + ")" + ext));
    const fs::path part(candidate.string() + ".part");
    std::error_code checkEc;
    if (fs::exists(candidate, checkEc) || checkEc ||
        fs::exists(part, checkEc) || checkEc) {
      continue;
    }
    std::ofstream file(part, std::ios::binary | std::ios::trunc);
    if (!file.is_open())
      continue;
    outPart.finalPath = candidate;
    outPart.partPath = part;
    outPart.out = std::move(file);
    return true;
  }
  outError = "Failed to allocate unique file name in downloads directory.";
  return false;
}

void sendCancel(const TcpSocket &sock, std::uint64_t transferId) {
  FileCancelPacket pkt;
  pkt.transferId = transferId;
  (void)sendPacket(sock, pkt);
}

void sendAck(const TcpSocket &sock, std::uint64_t transferId,
             FileAckStatus status, const std::string &msg) {
  FileAckPacket pkt;
  pkt.transferId = transferId;
  pkt.status = status;
  pkt.message = msg;
  (void)sendPacket(sock, pkt);
}

} // namespace

FileTransferService::FileTransferService(FileTransferConfig config)
    : config_(std::move(config)) {
  if (config_.chunkSize == 0)
    config_.chunkSize = DEFAULT_FILE_CHUNK_SIZE;
  else if (config_.chunkSize > MAX_FILE_CHUNK_SIZE)
    config_.chunkSize = MAX_FILE_CHUNK_SIZE;
  if (config_.downloadsDir.empty())
    config_.downloadsDir = "downloads";
  if (config_.connectTimeoutMs <= 0)
    config_.connectTimeoutMs = 5000;
  if (config_.ackTimeoutMs <= 0)
    config_.ackTimeoutMs = 10000;
  if (config_.receiveTimeoutMs <= 0)
    config_.receiveTimeoutMs = 30000;
}

FileTransferService::~FileTransferService() { stop(); }

void FileTransferService::setCallbacks(FileTransferCallbacks callbacks) {
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  callbacks_ = std::move(callbacks);
}

FileTransferCallbacks FileTransferService::getCallbacksSnapshot() const {
  std::lock_guard<std::mutex> lock(callbacksMutex_);
  return callbacks_;
}

bool FileTransferService::sendFileAsync(const PeerInfo &target,
                                        const std::string &rawPath,
                                        std::string &outError) {
  if (!running_.load()) {
    outError = "FileTransferService is shutting down.";
    return false;
  }
  if (target.ip.empty() || target.tcpPort == 0 || rawPath.empty()) {
    outError = "Invalid peer address or empty file path.";
    return false;
  }

  const fs::path filePath(rawPath);
  std::error_code ec;
  if (!fs::exists(filePath, ec) || !fs::is_regular_file(filePath, ec)) {
    outError = "File not found: " + rawPath;
    return false;
  }
  const std::uint64_t fileSize = fs::file_size(filePath, ec);
  if (ec || !std::ifstream(filePath, std::ios::binary).is_open()) {
    outError = "Cannot open file for reading: " + rawPath;
    return false;
  }

  reapFinishedWorkers();

  SendJob job;
  job.target = target;
  job.filePath = filePath.string();
  job.cleanName = sanitizeFileName(filePath.filename().string());
  job.fileSize = fileSize;
  job.transferId = nextTransferId_.fetch_add(1);

  std::shared_ptr<WorkerSlot> slot;
  try {
    slot = std::make_shared<WorkerSlot>();
  } catch (const std::exception &e) {
    outError = std::string("Cannot allocate transfer worker: ") + e.what();
    return false;
  }

  std::lock_guard<std::mutex> lock(workersMutex_);
  if (!running_.load()) {
    outError = "FileTransferService is shutting down.";
    return false;
  }

  try {
    workers_.push_back(slot);
    slot->thread =
        std::thread(&FileTransferService::runSendTransfer, this, slot, job);
  } catch (const std::exception &e) {
    if (!workers_.empty() && workers_.back() == slot)
      workers_.pop_back();
    outError = std::string("Cannot start file sender thread: ") + e.what();
    return false;
  }
  return true;
}

bool FileTransferService::runSendProtocol(TcpSocket &sock, const SendJob &job,
                                          std::string &outError) {
  if (!running_.load()) {
    outError = "Transfer cancelled during shutdown.";
    return false;
  }

  std::ifstream in(job.filePath, std::ios::binary);
  if (!in.is_open()) {
    outError = "Cannot open local file.";
    return false;
  }

  const SockAddr dst =
      (job.target.ip == "127.0.0.1")
          ? SockAddr::loopback(job.target.tcpPort, AF_INET)
          : SockAddr(job.target.ip, job.target.tcpPort, AF_INET);
  if (!dst.isValid() || !sock.connectTo(dst, config_.connectTimeoutMs)) {
    outError = "Failed to connect to peer (err=" +
               std::to_string(sock.lastError()) + ").";
    return false;
  }
  sock.setNoDelay(true);

  FileMetaPacket meta;
  meta.transferId = job.transferId;
  meta.fileSize = job.fileSize;
  meta.senderPeerId = config_.localPeerId;
  meta.senderName = config_.localName;
  meta.fileName = job.cleanName;
  if (!sendPacket(sock, meta)) {
    outError = "Failed to send FileMeta.";
    return false;
  }

  if (auto cb = getCallbacksSnapshot(); cb.onSendStarted) {
    try { cb.onSendStarted(job.transferId, job.cleanName, job.fileSize); } catch (...) {}
  }

  Crc32 crc;
  std::uint64_t sent = 0;
  int nextMilestone = 25;
  std::vector<std::uint8_t> buf(config_.chunkSize);

  while (running_.load() && sent < job.fileSize) {
    const std::uint64_t left = job.fileSize - sent;
    const std::size_t toRead = (left < config_.chunkSize)
                                   ? static_cast<std::size_t>(left)
                                   : config_.chunkSize;
    in.read(reinterpret_cast<char *>(buf.data()),
            static_cast<std::streamsize>(toRead));
    const std::streamsize got = in.gcount();
    if (got <= 0) {
      sendCancel(sock, job.transferId);
      outError = "Local file read interrupted before expected EOF.";
      return false;
    }

    FileChunkPacket chunk;
    chunk.transferId = job.transferId;
    chunk.offset = sent;
    chunk.data.assign(buf.begin(), buf.begin() + got);
    if (!sendPacket(sock, chunk)) {
      outError = running_.load() ? "Transfer interrupted while sending."
                                 : "Transfer cancelled during shutdown.";
      return false;
    }

    crc.update(chunk.data.data(), chunk.data.size());
    sent += chunk.data.size();

    if (job.fileSize > 0 && sent < job.fileSize) {
      const int pct = static_cast<int>((sent * 100ULL) / job.fileSize);
      int reachedMilestone = 0;
      while (nextMilestone < 100 && pct >= nextMilestone) {
        reachedMilestone = nextMilestone;
        nextMilestone += 25;
      }
      if (reachedMilestone > 0) {
        if (auto cb = getCallbacksSnapshot(); cb.onSendProgress) {
          try {
            cb.onSendProgress(job.transferId, job.cleanName, sent, job.fileSize,
                              reachedMilestone);
          } catch (...) {
          }
        }
      }
    }
  }

  if (!running_.load() || sent != job.fileSize) {
    sendCancel(sock, job.transferId);
    outError = !running_.load() ? "Transfer cancelled during shutdown."
                                : "File size changed during transfer.";
    return false;
  }

  FileEndPacket endPkt;
  endPkt.transferId = job.transferId;
  endPkt.totalBytes = sent;
  endPkt.crc32 = crc.value();
  if (!sendPacket(sock, endPkt)) {
    outError = "Failed to send FileEnd.";
    return false;
  }

  PacketHeader ackHdr;
  std::vector<std::uint8_t> ackPayload;
  const RecvPacketStatus ackStatus =
      recvPacket(sock, ackHdr, ackPayload, running_, config_.ackTimeoutMs);
  if (ackStatus != RecvPacketStatus::Ok || ackHdr.type != PacketType::FileAck) {
    outError = (ackStatus == RecvPacketStatus::Timeout)
                   ? "Timed out waiting for FileAck from peer."
                   : "Did not receive FileAck from peer.";
    return false;
  }

  ByteRead ackIn(ackPayload);
  FileAckPacket ack;
  if (!ack.decodePayload(ackIn) || ack.transferId != job.transferId) {
    outError = "Malformed FileAck from peer.";
    return false;
  }
  if (ack.status != FileAckStatus::Ok) {
    const std::string remoteMessage =
        sanitizeDisplayText(ack.message, MAX_FILE_ACK_MESSAGE_LENGTH);
    outError = remoteMessage.empty() ? fileAckStatusToString(ack.status)
                                     : remoteMessage;
    return false;
  }
  return true;
}

void FileTransferService::runSendTransfer(std::shared_ptr<WorkerSlot> slot,
                                          SendJob job) {
  auto sock = std::make_shared<TcpSocket>();
  std::string err;
  bool ok = false;

  if (!sock->openSocket(AF_INET)) {
    err = "Cannot open TCP socket.";
  } else {
    registerActiveSocket(sock);
    ok = runSendProtocol(*sock, job, err);
    closeActiveSocket(sock);
  }

  const auto cb = getCallbacksSnapshot();
  try {
    if (ok && cb.onSendCompleted)
      cb.onSendCompleted(job.transferId, job.cleanName, job.fileSize);
    else if (!ok && cb.onSendFailed)
      cb.onSendFailed(job.transferId, job.cleanName, err);
  } catch (...) {
  }
  slot->done.store(true);
}

bool FileTransferService::runReceiveProtocol(const TcpSocket &sock,
                                             const FileMetaPacket &meta,
                                             ReceiveOutcome &out) {
  ReservedPart part;
  const std::string cleanName = sanitizeFileName(meta.fileName);
  if (!reserveDownloadPaths(fs::path(config_.downloadsDir), cleanName,
                            meta.fileSize, downloadsMutex_, part,
                            out.message)) {
    out.ackStatus = FileAckStatus::IoError;
    return false;
  }

  Crc32 crc;
  out.ackStatus = FileAckStatus::Cancelled;
  out.message = "Receiver shutting down";

  while (running_.load()) {
    PacketHeader hdr;
    std::vector<std::uint8_t> payload;
    const RecvPacketStatus st =
        recvPacket(sock, hdr, payload, running_, config_.receiveTimeoutMs);
    if (st != RecvPacketStatus::Ok) {
      if (st == RecvPacketStatus::Stopped) {
        out.ackStatus = FileAckStatus::Cancelled;
        out.message = "Receiver shutting down";
      } else if (st == RecvPacketStatus::Closed) {
        out.ackStatus = FileAckStatus::SizeMismatch;
        out.message = "Sender disconnected before FileEnd";
      } else if (st == RecvPacketStatus::Timeout) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Timed out waiting for file data";
      } else {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Network/protocol error while receiving file";
      }
      break;
    }

    ByteRead in(payload);
    if (hdr.type == PacketType::FileChunk) {
      FileChunkPacket chunk;
      if (!chunk.decodePayload(in) || chunk.transferId != meta.transferId) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Invalid FileChunk";
        break;
      }
      if (chunk.data.empty()) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Empty FileChunk";
        break;
      }
      if (chunk.offset != out.receivedBytes ||
          out.receivedBytes > meta.fileSize ||
          chunk.data.size() > meta.fileSize - out.receivedBytes) {
        out.ackStatus = FileAckStatus::SizeMismatch;
        out.message = "Chunk offset or size exceeds FileMeta";
        break;
      }
      part.out.write(reinterpret_cast<const char *>(chunk.data.data()),
                     static_cast<std::streamsize>(chunk.data.size()));
      if (!part.out.good()) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Disk write failed";
        break;
      }
      crc.update(chunk.data.data(), chunk.data.size());
      out.receivedBytes += chunk.data.size();
    } else if (hdr.type == PacketType::FileEnd) {
      FileEndPacket endPkt;
      if (!endPkt.decodePayload(in) || endPkt.transferId != meta.transferId) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Invalid FileEnd";
        break;
      }
      if (out.receivedBytes != meta.fileSize ||
          endPkt.totalBytes != meta.fileSize) {
        out.ackStatus = FileAckStatus::SizeMismatch;
        out.message = "Received byte count does not match FileMeta";
        break;
      }
      if (crc.value() != endPkt.crc32) {
        out.ackStatus = FileAckStatus::CrcMismatch;
        out.message = "CRC32 checksum mismatch";
        break;
      }
      part.out.flush();
      part.out.close(); // Must close stream before fs::rename on Windows.
      if (part.out.fail()) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Failed to flush downloaded file";
        break;
      }
      std::error_code ec;
      if (fs::exists(part.finalPath, ec) || ec) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Destination file appeared during transfer";
        break;
      }
      fs::rename(part.partPath, part.finalPath, ec);
      if (ec) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Failed to save downloaded file";
        break;
      }
      out.finalPath = part.finalPath.string();
      out.ackStatus = FileAckStatus::Ok;
      out.message = "OK";
      return true;
    } else if (hdr.type == PacketType::FileCancel) {
      FileCancelPacket cancel;
      if (!cancel.decodePayload(in) || cancel.transferId != meta.transferId) {
        out.ackStatus = FileAckStatus::IoError;
        out.message = "Invalid FileCancel";
        break;
      }
      out.ackStatus = FileAckStatus::Cancelled;
      out.message = "Cancelled by sender";
      break;
    } else {
      out.ackStatus = FileAckStatus::IoError;
      out.message = "Unexpected packet type during file transfer";
      break;
    }
  }

  removePartFile(part.out, part.partPath);
  return false;
}

void FileTransferService::handleAcceptedFileConnection(
    std::shared_ptr<TcpSocket> sock, const std::string &remoteIp,
    const FileMetaPacket &meta) {
  if (!sock || !sock->isValid())
    return;

  registerActiveSocket(sock);
  const std::string cleanName = sanitizeFileName(meta.fileName);
  const std::string senderLabel =
      sanitizeSenderLabel(meta.senderName, remoteIp);

  ReceiveOutcome outcome;
  const bool ok = runReceiveProtocol(*sock, meta, outcome);
  sendAck(*sock, meta.transferId, ok ? FileAckStatus::Ok : outcome.ackStatus,
          outcome.message);

  closeActiveSocket(sock);

  const auto cb = getCallbacksSnapshot();
  try {
    if (ok && cb.onFileReceived)
      cb.onFileReceived(meta.transferId, senderLabel, outcome.finalPath,
                        outcome.receivedBytes);
    else if (!ok && cb.onReceiveFailed)
      cb.onReceiveFailed(meta.transferId, cleanName, outcome.message);
  } catch (...) {
  }
}

void FileTransferService::beginShutdown() {
  running_.store(false);
  // Keep the mutex while shutting sockets down so closeActiveSocket() cannot
  // close (and recycle) the descriptor concurrently with shutdown().
  std::lock_guard<std::mutex> lock(activeSocksMutex_);
  for (const auto &sock : activeSocks_) {
    if (sock)
      sock->shutdownSocket();
  }
}

void FileTransferService::stop() {
  beginShutdown();
  std::vector<std::shared_ptr<WorkerSlot>> toJoin;
  {
    std::lock_guard<std::mutex> lock(workersMutex_);
    toJoin = std::move(workers_);
  }
  for (const auto &slot : toJoin) {
    if (slot && slot->thread.joinable())
      slot->thread.join();
  }
}

std::string FileTransferService::sanitizeFileName(const std::string &raw) {
  std::string norm = raw;
  std::replace(norm.begin(), norm.end(), '\\', '/');
  const std::string base = fs::path(norm).filename().string();

  std::string out;
  out.reserve(base.size());
  for (char rawCh : base) {
    const auto ch = static_cast<unsigned char>(rawCh);
    if (ch < 32 || ch == 127)
      continue;
    const bool bad = (rawCh == '|' || rawCh == '/' || rawCh == '\\' ||
                      rawCh == ':' || rawCh == '*' || rawCh == '?' ||
                      rawCh == '"' || rawCh == '<' || rawCh == '>');
    out.push_back(bad ? '_' : rawCh);
  }
  if (out.empty() || out == "." || out == "..")
    return "received_file";
  out = clampLocalFileName(out, MAX_LOCAL_FILE_NAME_LENGTH);
  return out.empty() ? "received_file" : out;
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
  if (!sock)
    return;
  std::lock_guard<std::mutex> lock(activeSocksMutex_);
  activeSocks_.push_back(sock);
}

void FileTransferService::closeActiveSocket(
    const std::shared_ptr<TcpSocket> &sock) {
  if (!sock)
    return;
  std::lock_guard<std::mutex> lock(activeSocksMutex_);
  sock->closeSocket();
  for (auto it = activeSocks_.begin(); it != activeSocks_.end(); ++it) {
    if (*it == sock) {
      activeSocks_.erase(it);
      break;
    }
  }
}

void FileTransferService::reapFinishedWorkers() {
  std::vector<std::shared_ptr<WorkerSlot>> finished;
  {
    std::lock_guard<std::mutex> lock(workersMutex_);
    for (auto it = workers_.begin(); it != workers_.end();) {
      if ((*it)->done.load()) {
        finished.push_back(*it);
        it = workers_.erase(it);
      } else {
        ++it;
      }
    }
  }
  for (const auto &slot : finished) {
    if (slot->thread.joinable())
      slot->thread.join();
  }
}
