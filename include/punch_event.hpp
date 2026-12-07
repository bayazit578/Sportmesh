#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "config.hpp"
#include "sm_namespace.hpp"

BEGIN_SPORTMESH_NAMESPACE

struct PunchEvent {
  uint8_t uid[config::kUidSize_byte];
  uint16_t time;

  void serialize(std::vector<uint8_t>& packet) const {
    packet.assign(uid, uid + sizeof(uid));
    packet.push_back(static_cast<uint8_t>(time & 0xFF));
    packet.push_back(static_cast<uint8_t>(time >> 8));
  }

  static bool deserialize(const std::vector<uint8_t>& packet, PunchEvent& unpacked) {
    if (packet.size() != config::kPacketSize_byte) return false;
    std::memcpy(unpacked.uid, packet.data(), sizeof(unpacked.uid));
    const std::size_t time_offset = sizeof(unpacked.uid);
    unpacked.time = static_cast<uint16_t>(packet[time_offset])
                  | (static_cast<uint16_t>(packet[time_offset + 1]) << 8);
    return true;
  }
};

END_SPORTMESH_NAMESPACE
