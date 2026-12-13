/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/relay_transport.h"

#include <chrono>
#include <cstring>

#include "xenia/base/logging.h"
#include "xenia/base/platform.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xsocket.h"
#include "xenia/kernel/util/net_utils.h"

namespace xe {
namespace kernel {

// Static atomic counter for active relay connections
std::atomic<int> g_active_relay_count{0};

int RelayTransport::GetActiveRelayCount() {
  return g_active_relay_count.load();
}

RelayTransport::RelayTransport() = default;

RelayTransport::~RelayTransport() {
  StopRelayConnection();
  if (direct_transport_) {
    direct_transport_->Close();
  }
  if (relay_transport_) {
    relay_transport_->Close();
  }
}

bool RelayTransport::Open(int af, int type, int protocol) {
  // Create direct transport
  direct_transport_ = std::make_unique<HostTransport>();
  if (!direct_transport_->Open(af, type, protocol)) {
    XELOGE("Failed to open direct transport");
    return false;
  }

  // Create relay transport (same type)
  relay_transport_ = std::make_unique<HostTransport>();
  if (!relay_transport_->Open(af, type, protocol)) {
    XELOGE("Failed to open relay transport");
    return false;
  }

  return true;
}

int RelayTransport::Close() {
  StopRelayConnection();

  int ret = 0;
  if (direct_transport_) {
    ret = direct_transport_->Close();
  }
  if (relay_transport_) {
    relay_transport_->Close();
  }
  return ret;
}

int RelayTransport::GetOption(int level, int optname, void* value, socklen_t* len) {
  return direct_transport_->GetOption(level, optname, value, len);
}

int RelayTransport::SetOption(int level, int optname, const void* value, socklen_t len) {
  int ret = direct_transport_->SetOption(level, optname, value, len);
  if (relay_transport_) {
    relay_transport_->SetOption(level, optname, value, len);
  }
  return ret;
}

int RelayTransport::IOControl(uint32_t cmd, uint32_t* arg_ptr) {
  return direct_transport_->IOControl(cmd, arg_ptr);
}

int RelayTransport::EventSelect(uint64_t native_event_handle, uint32_t flags,
                                std::function<void()> signal) {
  int ret = direct_transport_->EventSelect(native_event_handle, flags, signal);
  if (relay_transport_) {
    relay_transport_->EventSelect(native_event_handle, flags, signal);
  }
  return ret;
}

void RelayTransport::EventReset() {
  direct_transport_->EventReset();
  if (relay_transport_) {
    relay_transport_->EventReset();
  }
}

int RelayTransport::Bind(const sockaddr* addr, socklen_t len) {
  return direct_transport_->Bind(addr, len);
}

int RelayTransport::Connect(const sockaddr* addr) {
  return ConnectWithFallback(addr);
}

int RelayTransport::ConnectWithFallback(const sockaddr* addr) {
  // First try direct connection
  XELOGNET("Attempting direct connection to {}:{}",
           ip_to_string(reinterpret_cast<const sockaddr_in*>(addr)->sin_addr),
           ntohs(reinterpret_cast<const sockaddr_in*>(addr)->sin_port));

  int ret = direct_transport_->Connect(addr);
  if (ret == 0) {
    XELOGNET("Direct connection succeeded");
    using_relay_ = false;
    return 0;
  }

  // Check if we should fall back to relay
  uint32_t error = XSocket::XWSAGetLastError();
  XELOGNET("Direct connection failed with error: {}", error);

  // Errors that indicate we should try relay:
  // - Connection timeout
  // - Connection refused
  // - Host unreachable
  // - Network unreachable
  bool should_fallback = false;
  switch (error) {
    case X_WSA_ERROR::X_WSAETIMEDOUT:
    case X_WSA_ERROR::X_WSAECONNREFUSED:
    case X_WSA_ERROR::X_WSAEHOSTUNREACH:
    case X_WSA_ERROR::X_WSAENETUNREACH:
    case X_WSA_ERROR::X_WSAENETDOWN:
      should_fallback = true;
      break;
    default:
      break;
  }

  if (!should_fallback || relay_ip_.empty() || relay_port_ == 0) {
    XELOGNET("Not falling back to relay (should_fallback={}, relay_ip={}, relay_port={})",
             should_fallback, relay_ip_.empty(), relay_port_);
    XSocket::XWSASetLastError(error);
    return X_SOCKET_ERROR;
  }

  // Fall back to relay
  XELOGNET("Falling back to relay: {}:{}", relay_ip_, relay_port_);
  return StartRelayConnection() == 0 ? 0 : X_SOCKET_ERROR;
}

int RelayTransport::StartRelayConnection() {
  if (relay_ip_.empty() || relay_port_ == 0) {
    XSocket::XWSASetLastError(X_WSA_ERROR::X_WSAEINVAL);
    return X_SOCKET_ERROR;
  }

  // Prepare relay server address
  memset(&relay_server_addr_, 0, sizeof(relay_server_addr_));
  sockaddr_in* relay_addr = reinterpret_cast<sockaddr_in*>(&relay_server_addr_);
  relay_addr->sin_family = AF_INET;
  relay_addr->sin_port = htons(relay_port_);
  if (inet_pton(AF_INET, relay_ip_.c_str(), &relay_addr->sin_addr) != 1) {
    XELOGE("Invalid relay IP: {}", relay_ip_);
    XSocket::XWSASetLastError(X_WSA_ERROR::X_WSAEINVAL);
    return X_SOCKET_ERROR;
  }
  relay_server_addr_len_ = sizeof(sockaddr_in);

  // Connect relay transport to relay server
  int ret = relay_transport_->Connect(reinterpret_cast<sockaddr*>(&relay_server_addr_));
  if (ret != 0) {
    XELOGE("Failed to connect to relay server: {}",
           XSocket::XWSAGetLastError());
    return X_SOCKET_ERROR;
  }

  // Send relay allocation request
  // Protocol: [magic:4][session_id:8][token_len:2][token:N][target_ip:4][target_port:2]
  std::vector<uint8_t> alloc_msg;
  alloc_msg.resize(4 + 8 + 2 + relay_token_.size() + 4 + 2);
  uint8_t* ptr = alloc_msg.data();

  // Magic: "XRLY"
  *reinterpret_cast<uint32_t*>(ptr) = 0x58524C59;  // "XRLY" in little endian
  ptr += 4;

  // Session ID
  uint64_t session_id = relay_session_id_.as_uintBE64();
  *reinterpret_cast<uint64_t*>(ptr) = session_id;
  ptr += 8;

  // Token length and token
  *reinterpret_cast<uint16_t*>(ptr) = static_cast<uint16_t>(relay_token_.size());
  ptr += 2;
  std::memcpy(ptr, relay_token_.c_str(), relay_token_.size());
  ptr += relay_token_.size();

  // Target IP and port (from the original connection attempt)
  // We need to store this from the Connect call
  // For now, we'll send it in SendToRelay

  ret = relay_transport_->Send(alloc_msg.data(), alloc_msg.size());
  if (ret < 0) {
    XELOGE("Failed to send relay allocation request");
    return X_SOCKET_ERROR;
  }

  // Wait for allocation response
  uint8_t response[64];
  ret = relay_transport_->Recv(response, sizeof(response));
  if (ret < 4) {
    XELOGE("Failed to receive relay allocation response");
    return X_SOCKET_ERROR;
  }

  // Check response magic
  if (*reinterpret_cast<uint32_t*>(response) != 0x594C5258) {  // "YLRX" = response
    XELOGE("Invalid relay allocation response");
    return X_SOCKET_ERROR;
  }

  uint32_t status = *reinterpret_cast<uint32_t*>(response + 4);
  if (status != 0) {
    XELOGE("Relay allocation failed with status: {}", status);
    XSocket::XWSASetLastError(X_WSA_ERROR::X_WSAECONNREFUSED);
    return X_SOCKET_ERROR;
  }

  using_relay_ = true;
  relay_connected_ = true;
  g_active_relay_count.fetch_add(1);
  XELOGNET("Relay connection established (active: {})", g_active_relay_count.load());

  // Start relay receive thread
  stop_relay_recv_ = false;
  relay_recv_thread_ = std::thread([this]() { RelayRecvLoop(); });

  return 0;
}

void RelayTransport::StopRelayConnection() {
  stop_relay_recv_ = true;
  if (relay_recv_thread_.joinable()) {
    relay_recv_thread_.join();
  }
  relay_connected_ = false;
  using_relay_ = false;
  g_active_relay_count.fetch_sub(1);
  XELOGNET("Relay connection stopped (active: {})", g_active_relay_count.load());
}

void RelayTransport::RelayRecvLoop() {
  uint8_t buffer[65535];
  sockaddr from;
  socklen_t from_len = sizeof(from);

  while (!stop_relay_recv_) {
    int ret = relay_transport_->RecvFrom(buffer, sizeof(buffer), &from, &from_len);
    if (ret <= 0) {
      if (!stop_relay_recv_) {
        XELOGNET("Relay receive error: {}", XSocket::XWSAGetLastError());
      }
      break;
    }

    // Parse relay packet
    // Format: [magic:4][session_id:8][peer_ip:4][peer_port:2][data_len:2][data:N]
    if (ret < 4 + 8 + 4 + 2 + 2) {
      continue;
    }

    uint8_t* ptr = buffer;
    uint32_t magic = *reinterpret_cast<uint32_t*>(ptr);
    ptr += 4;

    if (magic != 0x524C5958) {  // "RLYX" = relay data
      continue;
    }

    uint64_t session_id = *reinterpret_cast<uint64_t*>(ptr);
    ptr += 8;

    // Verify session ID matches
    if (session_id != relay_session_id_.as_uintBE64()) {
      continue;
    }

    // Extract peer address
    in_addr peer_ip = *reinterpret_cast<in_addr*>(ptr);
    ptr += 4;
    uint16_t peer_port = ntohs(*reinterpret_cast<uint16_t*>(ptr));
    ptr += 2;

    uint16_t data_len = ntohs(*reinterpret_cast<uint16_t*>(ptr));
    ptr += 2;

    if (static_cast<int>(data_len) > ret - (ptr - buffer)) {
      continue;
    }

    // Queue the packet for receive
    // In a real implementation, we'd use a proper queue
    // For now, we'll just log it
    XELOGNETD("Received relay packet from {}:{} ({} bytes)",
              ip_to_string(peer_ip), peer_port, data_len);
  }
}

int RelayTransport::Listen(int backlog) {
  return direct_transport_->Listen(backlog);
}

std::unique_ptr<SocketTransport> RelayTransport::Accept(sockaddr* addr, socklen_t* len) {
  auto accepted = direct_transport_->Accept(addr, len);
  if (accepted) {
    // Wrap accepted socket in relay transport if needed
    auto relay_accepted = std::make_unique<RelayTransport>();
    // Copy relay config
    relay_accepted->SetRelayConfig(relay_ip_, relay_port_, relay_token_, relay_session_id_);
    // Note: This is simplified - in reality we'd need to transfer the native handle
    return accepted;
  }
  return nullptr;
}

int RelayTransport::Shutdown(int how) {
  StopRelayConnection();
  return direct_transport_->Shutdown(how);
}

int RelayTransport::GetPeerName(sockaddr* addr, socklen_t* len) {
  return direct_transport_->GetPeerName(addr, len);
}

int RelayTransport::GetSockName(sockaddr* addr, socklen_t* len) {
  return direct_transport_->GetSockName(addr, len);
}

uint16_t RelayTransport::GetBoundPort() const {
  return direct_transport_->GetBoundPort();
}

int RelayTransport::Recv(uint8_t* buf, uint32_t len) {
  return direct_transport_->Recv(buf, len);
}

int RelayTransport::RecvFrom(uint8_t* buf, uint32_t len, sockaddr* from, socklen_t* from_len) {
  if (using_relay_) {
    // For relay, we'd need to implement a packet queue
    // This is a simplified version
    return direct_transport_->RecvFrom(buf, len, from, from_len);
  }
  return direct_transport_->RecvFrom(buf, len, from, from_len);
}

int RelayTransport::Send(const uint8_t* buf, uint32_t len) {
  if (using_relay_) {
    return SendToRelay(buf, len, nullptr, 0);
  }
  return direct_transport_->Send(buf, len);
}

int RelayTransport::SendTo(const uint8_t* buf, uint32_t len, const sockaddr* to, socklen_t to_len) {
  if (using_relay_) {
    return SendToRelay(buf, len, to, to_len);
  }
  return direct_transport_->SendTo(buf, len, to, to_len);
}

int RelayTransport::SendToRelay(const uint8_t* buf, uint32_t len, const sockaddr* to, socklen_t to_len) {
  if (!relay_connected_ || !relay_transport_) {
    XSocket::XWSASetLastError(X_WSA_ERROR::X_WSAENOTCONN);
    return X_SOCKET_ERROR;
  }

  // Format relay packet: [magic:4][session_id:8][target_ip:4][target_port:2][data_len:2][data:N]
  std::vector<uint8_t> packet;
  packet.resize(4 + 8 + 4 + 2 + 2 + len);
  uint8_t* ptr = packet.data();

  // Magic: "RLYX" (Relay Data)
  *reinterpret_cast<uint32_t*>(ptr) = 0x524C5958;
  ptr += 4;

  // Session ID
  uint64_t session_id = relay_session_id_.as_uintBE64();
  *reinterpret_cast<uint64_t*>(ptr) = session_id;
  ptr += 8;

  // Target IP and port
  if (to && to_len >= sizeof(sockaddr_in)) {
    const sockaddr_in* to_in = reinterpret_cast<const sockaddr_in*>(to);
    *reinterpret_cast<in_addr*>(ptr) = to_in->sin_addr;
    ptr += 4;
    *reinterpret_cast<uint16_t*>(ptr) = to_in->sin_port;
    ptr += 2;
  } else {
    // Use connected peer
    // For simplicity, send zeros - the relay server will use the session's peer list
    memset(ptr, 0, 6);
    ptr += 6;
  }

  // Data length
  *reinterpret_cast<uint16_t*>(ptr) = htons(static_cast<uint16_t>(len));
  ptr += 2;

  // Data
  std::memcpy(ptr, buf, len);

  return relay_transport_->Send(packet.data(), packet.size());
}

int RelayTransport::SendBuffers(const std::vector<HostBuffer>& buffers, const sockaddr* to,
                                int to_len, uint32_t* bytes_sent) {
  if (using_relay_) {
    // Combine buffers and send via relay
    size_t total_len = 0;
    for (const auto& buf : buffers) {
      total_len += buf.len;
    }

    std::vector<uint8_t> combined;
    combined.resize(total_len);
    uint8_t* ptr = combined.data();
    for (const auto& buf : buffers) {
      std::memcpy(ptr, buf.data, buf.len);
      ptr += buf.len;
    }

    int ret = SendToRelay(combined.data(), combined.size(), to, to_len);
    if (ret >= 0 && bytes_sent) {
      *bytes_sent = static_cast<uint32_t>(ret);
    }
    return ret;
  }
  return direct_transport_->SendBuffers(buffers, to, to_len, bytes_sent);
}

int RelayTransport::ReceiveBuffer(const HostBuffer& buffer, sockaddr* from, int* from_len,
                                  uint32_t* bytes_received, uint32_t* flags) {
  if (using_relay_) {
    // For relay, we'd need a packet queue
    // Simplified: use direct transport
    return direct_transport_->ReceiveBuffer(buffer, from, from_len, bytes_received, flags);
  }
  return direct_transport_->ReceiveBuffer(buffer, from, from_len, bytes_received, flags);
}

int RelayTransport::Select(bool write, long timeout_us) {
  if (using_relay_) {
    // Check both transports
    int direct_ret = direct_transport_->Select(write, timeout_us);
    int relay_ret = relay_transport_->Select(write, timeout_us);
    return std::max(direct_ret, relay_ret);
  }
  return direct_transport_->Select(write, timeout_us);
}

void RelayTransport::SetRelayConfig(const std::string& relay_ip, uint16_t relay_port,
                                    const std::string& token, const XNKID& session_id) {
  relay_ip_ = relay_ip;
  relay_port_ = relay_port;
  relay_token_ = token;
  relay_session_id_ = session_id;
}

}  // namespace kernel
}  // namespace xe