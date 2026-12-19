/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_STEAM_NET_H_
#define XENIA_KERNEL_STEAM_NET_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace xe {
namespace kernel {

class SteamTransport;

// A UDP datagram received from a Steam peer.
struct SteamDatagram {
  // Raw sockaddr_in values (network byte order for the address, as stored in
  // in_addr::s_addr and sockaddr_in::sin_port).
  uint32_t src_ip = 0;
  uint16_t src_port = 0;
  std::vector<uint8_t> data;
};

// Owns the Steamworks client instance and carries guest UDP traffic between
// peers over Steam Networking Messages (P2P + SDR relay).
class SteamNet {
 public:
  static SteamNet& Get();

  void Initialize();
  void Shutdown();

  bool IsInitialized() const;
  bool IsFailed() const;
  uint64_t GetLocalSteamID() const;
  size_t GetActivePeerCount() const;

  // Ports are host byte order guest ports.
  bool PreparePeer(uint64_t steam_id);
  void WarmHost(uint64_t steam_id, uint64_t session_id, bool from_invite = false);
  bool ConsumeInviteWarmup(uint64_t steam_id, uint64_t session_id);
  bool SendToPeer(uint64_t steam_id, uint16_t dst_port, uint16_t src_port,
                  const uint8_t* data, size_t len);

  void SetTransportPort(SteamTransport* transport, uint16_t old_port,
                        uint16_t new_port);

  bool HasPendingRead(uint16_t port) const;
  bool PopDatagram(uint16_t port, SteamDatagram* out);

 private:
  SteamNet();
  ~SteamNet();

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_STEAM_NET_H_
