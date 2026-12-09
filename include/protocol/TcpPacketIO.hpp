#pragma once
#include "net/TcpSocket.hpp"
#include "protocol/Packet.hpp"
#include <atomic>
#include <cstdint>
#include <vector>

enum class RecvPacketStatus {
  Ok,
  Closed,        // Clean peer EOF (lastError() == 0)
  Stopped,       // Cancelled via running == false
  Timeout,       // totalTimeoutMs elapsed before packet arrived
  ProtocolError, // Invalid magic, version, type, or oversized payloadLength
  SocketError,   // Network/socket error during wait or recv
};

// Serializes pkt via Packet::serializeTo and sends all bytes on sock.
// Returns false if serialization fails (oversize) or TcpSocket::sendAll fails.
bool sendPacket(const TcpSocket &sock, const Packet &pkt);

// Waits for the next framed Packet on sock while polling running every 200ms,
// then reads the 8-byte header and exact payloadLength bytes via TcpSocket::recvAll.
// If totalTimeoutMs > 0, returns Timeout if no packet arrives within that window.
RecvPacketStatus recvPacket(const TcpSocket &sock, PacketHeader &outHeader,
                            std::vector<std::uint8_t> &outPayload,
                            const std::atomic<bool> &running,
                            int totalTimeoutMs = 0);
