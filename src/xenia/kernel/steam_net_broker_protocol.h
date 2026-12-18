/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_STEAM_NET_BROKER_PROTOCOL_H_
#define XENIA_KERNEL_STEAM_NET_BROKER_PROTOCOL_H_

#include <cstdint>

namespace xe {
namespace kernel {
namespace steam_net_broker {

constexpr uint32_t kMagic = 0x42534E58;  // XNSB
constexpr uint16_t kPort = 49823;
constexpr uint32_t kSteamPacketMagic = 0x31534E58;  // XNS1
constexpr int kSteamChannel = 0;

enum class Type : uint8_t {
  Hello = 1,
  Status = 2,
  Send = 3,
  Incoming = 4,
  Stop = 5,
  Traffic = 6,
  Prepare = 7,
  Ready = 8,
};

#pragma pack(push, 1)
struct Header {
  uint32_t magic;
  uint64_t token;
  Type type;
  uint8_t reserved[3];
};

struct Status {
  Header header;
  uint64_t local_steam_id;
  uint32_t peer_count;
  uint32_t initialized;
};

// Optional diagnostic packet. Keep the startup Status layout compatible.
struct Traffic {
  Header header;
  uint32_t queued;
  uint32_t received;
  uint32_t failed;
  int32_t last_result;
  int32_t last_disconnect;
};

struct Send {
  Header header;
  uint64_t peer_steam_id;
  uint16_t dst_port;
  uint16_t src_port;
  uint32_t src_ip;
  uint32_t data_size;
};

struct SteamPacketHeader {
  uint32_t magic;
  uint16_t dst_port;
  uint16_t src_port;
  uint32_t src_ip;
};

struct Incoming {
  Header header;
  uint64_t peer_steam_id;
  uint32_t data_size;
};
#pragma pack(pop)

}  // namespace steam_net_broker
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_STEAM_NET_BROKER_PROTOCOL_H_
