#include "protocol/discovery/DiscoveryPacket.hpp"
#include <utility>
void DiscoveryPacket::encodePayload(ByteWrite &out) const
{
    // cut name to 32 byte for safety and save [2B length + string]
    const std::string safeName =
        (name.size() > DISCOVERY_NAME_SIZE) ? name.substr(0, DISCOVERY_NAME_SIZE) : name;
    out.writeString(safeName);

    // TcpPort (2B) -> status (1B) -> PeerID (4B)
    out.writeU16(tcpPort);
    out.writeU8(static_cast<std::uint8_t>(status));
    out.writeU32(peerId);
}

bool DiscoveryPacket::decodePayload(ByteRead &in)
{
    // Create temporary decoded variables
    std::string decodedName;
    std::uint16_t decodedPort = 0;
    std::uint8_t rawStatus = 0;
    std::uint32_t decodedPeerId = 0;

    // Read to check, then save to tmp variables
    if (!in.readString(decodedName, DISCOVERY_NAME_SIZE))
        return false;
    if (!in.readU16(decodedPort))
        return false;
    if (!in.readU8(rawStatus))
        return false;
    if (!in.readU32(decodedPeerId))
        return false;

    // Check status
    if (rawStatus != static_cast<std::uint8_t>(PeerStatus::Offline) && rawStatus != static_cast<std::uint8_t>(PeerStatus::Online) &&
        rawStatus != static_cast<std::uint8_t>(PeerStatus::Away))
    {
        return false;
    }

    name = std::move(decodedName);
    tcpPort = decodedPort;
    status = static_cast<PeerStatus>(rawStatus);
    peerId = decodedPeerId;
    return true;
}