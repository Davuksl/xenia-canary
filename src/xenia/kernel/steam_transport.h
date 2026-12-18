/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 * ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_STEAM_TRANSPORT_H_
#define XENIA_KERNEL_STEAM_TRANSPORT_H_

#include <atomic>
#include <functional>
#include <mutex>

#include "xenia/kernel/host_transport.h"
#include "xenia/kernel/socket_transport.h"

namespace xe {
namespace kernel {

// Wraps a host socket. Packets addressed to a peer with a known SteamID are
// sent over Steam Networking Messages (reliable or unreliable). Incoming Steam
// packets are injected into the receive path. Anything without a known Steam
// peer keeps using the host socket, so LAN/direct traffic still works.
// Supports both datagram (UDP) and stream (TCP) traffic.
class SteamTransport final : public SocketTransport {
 public:
  SteamTransport();
  ~SteamTransport() override;

  // Called by SteamNet when a datagram is queued for this transport's port.
  void NotifySteamRead();

  uint64_t native_handle() const override;
  void SetGuestPort(uint16_t guest_port) override;
  bool HasPendingRead() const override;
  bool NeedsPolling() const override;

  bool Open(int af, int type, int protocol) override;
  int Close() override;
  int GetOption(int level, int optname, void* value,
                socklen_t* len) override;
  int SetOption(int level, int optname, const void* value,
                socklen_t len) override;
  int IOControl(uint32_t cmd, uint32_t* arg_ptr) override;
  int EventSelect(uint64_t native_event_handle, uint32_t flags,
                  std::function<void()> signal) override;
  void EventReset() override;
  int Bind(const sockaddr* addr, socklen_t len) override;
  int Connect(const sockaddr* addr) override;
  int Listen(int backlog) override;
  std::unique_ptr<SocketTransport> Accept(sockaddr* addr,
                                          socklen_t* len) override;
  int Shutdown(int how) override;
  int GetPeerName(sockaddr* addr, socklen_t* len) override;
  int GetSockName(sockaddr* addr, socklen_t* len) override;
  uint16_t GetBoundPort() const override;
  int Recv(uint8_t* buf, uint32_t len) override;
  int RecvFrom(uint8_t* buf, uint32_t len, sockaddr* from,
               socklen_t* from_len) override;
  int Send(const uint8_t* buf, uint32_t len) override;
  int SendTo(const uint8_t* buf, uint32_t len, const sockaddr* to,
             socklen_t to_len) override;
  int SendBuffers(const std::vector<HostBuffer>& buffers, const sockaddr* to,
                  int to_len, uint32_t* bytes_sent) override;
  int ReceiveBuffer(const HostBuffer& buffer, sockaddr* from, int* from_len,
                    uint32_t* bytes_received, uint32_t* flags) override;
  int Select(bool write, long timeout_us) override;

 private:
  uint16_t EffectiveGuestPort() const;
  int SendSteam(const uint8_t* buf, uint32_t len);
  bool PopSteamDatagram(uint8_t* buf, uint32_t len, sockaddr* from,
                        socklen_t* from_len, int* result);
  void UnregisterPort();

  // Steam connection ID for reliable streams (k_CSteamID_Invalid if none)
  uint64_t steam_connection_id_ = 0;

  HostTransport host_;
  std::atomic<uint16_t> guest_port_{0};
  bool datagram_ = false;   // true = UDP mode, false = stream (TCP) mode
  bool connected_via_steam_ = false;

  // For stream mode: buffered data received from Steam but not yet read
  std::vector<uint8_t> steam_input_buffer_;
  size_t steam_input_offset_ = 0;

  sockaddr_storage peer_ = {};
  socklen_t peer_len_ = 0;
  bool has_peer_ = false;

  std::atomic<bool> event_select_active_{false};
  std::atomic<uint32_t> event_flags_{0};
  std::atomic<bool> event_read_armed_{true};
  std::mutex event_mutex_;
  std::function<void()> event_signal_;
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_STEAM_TRANSPORT_H_