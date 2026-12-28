#include "protocol/TcpPacketIO.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

namespace {

RecvPacketStatus
recvExactWithDeadline(const TcpSocket &sock, std::uint8_t *dst,
                      std::size_t totalBytes, const std::atomic<bool> &running,
                      bool hasDeadline,
                      std::chrono::steady_clock::time_point deadline) {
  std::size_t received = 0;
  while (received < totalBytes) {
    if (!running.load())
      return RecvPacketStatus::Stopped;

    int sliceMs = 200;
    if (hasDeadline) {
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline)
        return RecvPacketStatus::Timeout;
      const auto rem =
          std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
              .count();
      sliceMs = static_cast<int>(std::min<long long>(200, rem));
      if (sliceMs <= 0)
        sliceMs = 1;
    }

    const int wr = sock.waitReadable(sliceMs);
    if (wr == 0)
      continue;
    if (wr < 0)
      return running.load() ? RecvPacketStatus::SocketError
                            : RecvPacketStatus::Stopped;

    int err = 0;
    const NetResult n = sock.recvSome(dst + received, totalBytes - received, err);
    if (n > 0) {
      received += static_cast<std::size_t>(n);
      continue;
    }
    if (!running.load())
      return RecvPacketStatus::Stopped;
    if (n == 0)
      return RecvPacketStatus::Closed;
    return RecvPacketStatus::SocketError;
  }
  return RecvPacketStatus::Ok;
}

} // namespace

bool sendPacket(const TcpSocket &sock, const Packet &pkt) {
  std::vector<std::uint8_t> wire;
  if (!pkt.serializeTo(wire))
    return false;
  return sock.sendAll(wire.data(), wire.size());
}

RecvPacketStatus recvPacket(const TcpSocket &sock, PacketHeader &outHeader,
                            std::vector<std::uint8_t> &outPayload,
                            const std::atomic<bool> &running,
                            int totalTimeoutMs) {
  outPayload.clear();
  if (!sock.isValid())
    return RecvPacketStatus::SocketError;

  const bool hasDeadline = (totalTimeoutMs > 0);
  const auto deadline =
      hasDeadline
          ? std::chrono::steady_clock::now() +
                std::chrono::milliseconds(totalTimeoutMs)
          : std::chrono::steady_clock::time_point{};

  std::array<std::uint8_t, PACKET_HEADER_SIZE> hdrBuf{};
  RecvPacketStatus status = recvExactWithDeadline(
      sock, hdrBuf.data(), hdrBuf.size(), running, hasDeadline, deadline);
  if (status != RecvPacketStatus::Ok)
    return status;

  ByteRead hdrIn(hdrBuf.data(), hdrBuf.size());
  PacketHeader parsedHeader;
  if (!Packet::decodeHeader(hdrIn, parsedHeader))
    return RecvPacketStatus::ProtocolError;

  if (parsedHeader.payloadLength > 0) {
    outPayload.resize(parsedHeader.payloadLength);
    status = recvExactWithDeadline(sock, outPayload.data(), outPayload.size(),
                                   running, hasDeadline, deadline);
    if (status != RecvPacketStatus::Ok) {
      outPayload.clear();
      return status;
    }
  }

  outHeader = parsedHeader;
  return RecvPacketStatus::Ok;
}
