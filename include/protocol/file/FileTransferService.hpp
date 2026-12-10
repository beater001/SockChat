#pragma once
#include "net/TcpSocket.hpp"
#include "protocol/discovery/DiscoveryService.hpp"
#include "protocol/file/FilePacket.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct FileTransferConfig {
  std::uint32_t localPeerId = 0;
  std::string localName = "Anonymous";
  std::string downloadsDir = "downloads";
  std::size_t chunkSize = DEFAULT_FILE_CHUNK_SIZE;
  int connectTimeoutMs = 5000;
  int ackTimeoutMs = 10000;
  // Maximum time to wait for the next packet while receiving a file.
  int receiveTimeoutMs = 30000;
};

// All callbacks are invoked outside internal mutexes. Implementations must not
// call stop() or destroy FileTransferService from inside a callback.
struct FileTransferCallbacks {
  std::function<void(std::uint64_t transferId, const std::string &fileName,
                     std::uint64_t totalBytes)>
      onSendStarted;
  // Emitted at milestone percentages (25%, 50%, 75%) during transfer.
  std::function<void(std::uint64_t transferId, const std::string &fileName,
                     std::uint64_t sentBytes, std::uint64_t totalBytes,
                     int percent)>
      onSendProgress;
  std::function<void(std::uint64_t transferId, const std::string &fileName,
                     std::uint64_t totalBytes)>
      onSendCompleted;
  std::function<void(std::uint64_t transferId, const std::string &fileName,
                     const std::string &reason)>
      onSendFailed;

  std::function<void(std::uint64_t transferId, const std::string &senderName,
                     const std::string &savedPath, std::uint64_t totalBytes)>
      onFileReceived;
  std::function<void(std::uint64_t transferId, const std::string &fileName,
                     const std::string &reason)>
      onReceiveFailed;
};

// Manages concurrent TCP file transfers:
// - Outgoing: sendFileAsync() spawns 1 dedicated "File sender" thread and
//   TCP connection per transfer so chatting never blocks.
// - Incoming: TcpAcceptor dispatches FileMeta packets into
//   handleAcceptedFileConnection(), saving safely via <file>.part + CRC32
//   verification into config_.downloadsDir, and deleting .part on any failure.
class FileTransferService {
public:
  explicit FileTransferService(FileTransferConfig config);
  ~FileTransferService();

  FileTransferService(const FileTransferService &) = delete;
  FileTransferService &operator=(const FileTransferService &) = delete;

  void setCallbacks(FileTransferCallbacks callbacks);

  // Validates target peer and local file path (must exist, be a regular file,
  // and open cleanly for reading; 0-byte files are allowed).
  // If invalid, writes user-facing reason to `outError` and returns false.
  // Otherwise, launches an asynchronous File sender thread and returns true.
  bool sendFileAsync(const PeerInfo &target, const std::string &rawPath,
                     std::string &outError);

  // Handles an incoming file connection on TcpAcceptor's receiver thread:
  // 1. Sanitizes meta.fileName and reserves unique path in downloadsDir (+
  // ".part").
  // 2. Streams FileChunk packets verifying transferId & sequential offset,
  //    writing bytes and updating Crc32.
  // 3. On FileEnd: checks receivedBytes == meta.fileSize == end.totalBytes and
  //    crc32 match; closes file and renames .part -> finalPath; sends
  //    FileAck::Ok.
  // 4. On any I/O, size, CRC, timeout, FileCancel, or shutdown error: closes
  //    and deletes the .part file, sends appropriate FileAck, and invokes
  //    onReceiveFailed.
  void handleAcceptedFileConnection(std::shared_ptr<TcpSocket> sock,
                                    const std::string &remoteIp,
                                    const FileMetaPacket &meta);

  // Phase 1 of shutdown: sets running_ = false and calls shutdownSocket() on
  // all active outgoing/incoming file sockets so in-flight transfers abort
  // cleanly.
  void beginShutdown();

  // Phase 2 of shutdown: calls beginShutdown() and joins all outgoing sender
  // threads. Incoming receiver threads are owned and joined by
  // TcpAcceptor::stop(), so callers must invoke beginShutdown() before stopping
  // the acceptor to unblock in-flight receives.
  void stop();

  // Strips directory components ("../", "/", "\\") and unsafe characters,
  // returning a safe basename (fallback "received_file").
  static std::string sanitizeFileName(const std::string &raw);

  // Formats byte sizes cleanly (e.g., "512 B", "14.2 KB", "2.4 MB").
  static std::string formatByteSize(std::uint64_t bytes);

private:
  struct WorkerSlot {
    std::thread thread;
    std::atomic<bool> done{false};
  };

  struct SendJob {
    PeerInfo target;
    std::string filePath;
    std::string cleanName;
    std::uint64_t fileSize = 0;
    std::uint64_t transferId = 0;
  };

  struct ReceiveOutcome {
    std::string finalPath;
    std::uint64_t receivedBytes = 0;
    FileAckStatus ackStatus = FileAckStatus::IoError;
    std::string message;
  };

  FileTransferCallbacks getCallbacksSnapshot() const;
  void runSendTransfer(std::shared_ptr<WorkerSlot> slot, SendJob job);
  bool runSendProtocol(TcpSocket &sock, const SendJob &job,
                       std::string &outError);
  bool runReceiveProtocol(const TcpSocket &sock, const FileMetaPacket &meta,
                          ReceiveOutcome &out);
  void registerActiveSocket(const std::shared_ptr<TcpSocket> &sock);
  void closeActiveSocket(const std::shared_ptr<TcpSocket> &sock);
  void reapFinishedWorkers();

  FileTransferConfig config_;
  std::atomic<bool> running_{true};
  std::atomic<std::uint64_t> nextTransferId_{1};

  mutable std::mutex callbacksMutex_;
  FileTransferCallbacks callbacks_;

  std::mutex downloadsMutex_;

  std::mutex activeSocksMutex_;
  std::vector<std::shared_ptr<TcpSocket>> activeSocks_;

  std::mutex workersMutex_;
  std::vector<std::shared_ptr<WorkerSlot>> workers_;
};
