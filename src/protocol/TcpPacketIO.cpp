#include "protocol/TcpPacketIO.hpp"
#include <algorithm>
#include <array>
#include <chrono>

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

  while (running.load()) {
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
    if (wr > 0)
      break;
    if (wr < 0)
      return running.load() ? RecvPacketStatus::SocketError
                            : RecvPacketStatus::Stopped;
  }

  if (!running.load())
    return RecvPacketStatus::Stopped;

  std::array<std::uint8_t, PACKET_HEADER_SIZE> hdrBuf{};
  if (!sock.recvAll(hdrBuf.data(), hdrBuf.size())) {
    if (!running.load())
      return RecvPacketStatus::Stopped;
    return (sock.lastError() == 0) ? RecvPacketStatus::Closed
                                   : RecvPacketStatus::SocketError;
  }

  ByteRead hdrIn(hdrBuf.data(), hdrBuf.size());
  if (!Packet::decodeHeader(hdrIn, outHeader))
    return RecvPacketStatus::ProtocolError;

  if (outHeader.payloadLength > 0) {
    outPayload.resize(outHeader.payloadLength);
    if (!sock.recvAll(outPayload.data(), outPayload.size())) {
      outPayload.clear();
      if (!running.load())
        return RecvPacketStatus::Stopped;
      return (sock.lastError() == 0) ? RecvPacketStatus::Closed
                                     : RecvPacketStatus::SocketError;
    }
  }

  return RecvPacketStatus::Ok;
}
