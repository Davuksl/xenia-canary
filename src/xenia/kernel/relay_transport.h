/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_RELAY_TRANSPORT_H_
#define XENIA_KERNEL_RELAY_TRANSPORT_H_

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "xenia/kernel/host_transport.h"
#include "xenia/kernel/socket_transport.h"
#include "xenia/kernel/XLiveAPI.h"

namespace xe {
namespace kernel {

// A transport that wraps HostTransport and adds relay fallback for P2P connections.
// When direct connection fails, it automatically falls back to relay server.
class RelayTransport final : public SocketTransport {
 public:
  RelayTransport();
  ~RelayTransport() override;

  bool Open(int af, int type, int protocol) override;
  int Close() override;

  int GetOption(int level, int optname, void* value, socklen_t* len) override;
  int SetOption(int level, int optname, const void* value, socklen_t len) override;
  int IOControl(uint32_t cmd, uint32_t* arg_ptr) override;
  int EventSelect(uint64_t native_event_handle, uint32_t flags,
                  std::function<void()> signal) override;
  void EventReset() override;

  int Bind(const sockaddr* addr, socklen_t len) override;
  int Connect(const sockaddr* addr) override;
  int Listen(int backlog) override;
  std::unique_ptr<SocketTransport> Accept(sockaddr* addr, socklen_t* len) override;
  int Shutdown(int how) override;

  int GetPeerName(sockaddr* addr, socklen_t* len) override;
  int GetSockName(sockaddr* addr, socklen_t* len) override;
  uint16_t GetBoundPort() const override;

  int Recv(uint8_t* buf, uint32_t len) override;
  int RecvFrom(uint8_t* buf, uint32_t len, sockaddr* from, socklen_t* from_len) override;
  int Send(const uint8_t* buf, uint32_t len) override;
  int SendTo(const uint8_t* buf, uint32_t len, const sockaddr* to, socklen_t to_len) override;

  int SendBuffers(const std::vector<HostBuffer>& buffers, const sockaddr* to,
                  int to_len, uint32_t* bytes_sent) override;
  int ReceiveBuffer(const HostBuffer& buffer, sockaddr* from, int* from_len,
                    uint32_t* bytes_received, uint32_t* flags) override;

  int Select(bool write, long timeout_us) override;

  // Set relay configuration for this transport
  void SetRelayConfig(const std::string& relay_ip, uint16_t relay_port,
                      const std::string& token, const XNKID& session_id);

  // Check if currently using relay
  bool IsUsingRelay() const { return using_relay_; }

  // Check if relay connection is established
  bool IsRelayConnected() const { return relay_connected_.load(); }

  // Static counter for active relay connections
  static int GetActiveRelayCount();

 private:
  // Try to connect directly, fall back to relay on failure
  int ConnectWithFallback(const sockaddr* addr);

  // Send via relay server
  int SendToRelay(const uint8_t* buf, uint32_t len, const sockaddr* to, socklen_t to_len);

  // Receive from relay server
  int RecvFromRelay(uint8_t* buf, uint32_t len, sockaddr* from, socklen_t* from_len);

  // Relay connection management
  int StartRelayConnection();
  void StopRelayConnection();
  void RelayRecvLoop();

  std::unique_ptr<HostTransport> direct_transport_;
  std::unique_ptr<HostTransport> relay_transport_;

  // Relay configuration
  std::string relay_ip_;
  uint16_t relay_port_ = 0;
  std::string relay_token_;
  XNKID relay_session_id_ = {};

  // State
  std::atomic<bool> using_relay_{false};
  std::atomic<bool> relay_connected_{false};
  sockaddr_storage relay_server_addr_ = {};
  socklen_t relay_server_addr_len_ = 0;

  // For relay protocol
  std::thread relay_recv_thread_;
  std::atomic<bool> stop_relay_recv_{false};
};

}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_RELAY_TRANSPORT_H_