/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 * ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/steam_transport.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/kernel/util/net_utils.h"
#include "xenia/kernel/XLiveAPI.h"
#include "xenia/kernel/steam_net.h"
#include "xenia/kernel/xsocket.h"

namespace xe {
namespace kernel {

SteamTransport::SteamTransport() = default;

SteamTransport::~SteamTransport() { UnregisterPort(); }

void SteamTransport::UnregisterPort() {
  event_select_active_.store(false);
  const uint16_t old_port = guest_port_.exchange(0);
  if (old_port) {
    SteamNet::Get().SetTransportPort(this, old_port, 0);
  }
  std::lock_guard<std::mutex> lock(event_mutex_);
  event_signal_ = nullptr;
  steam_input_buffer_.clear();
  steam_input_offset_ = 0;
  steam_connection_id_ = 0;
  connected_via_steam_ = false;
}

uint64_t SteamTransport::native_handle() const {
  return host_.native_handle();
}

void SteamTransport::SetGuestPort(uint16_t guest_port) {
  const uint16_t old_port = guest_port_.exchange(guest_port);
  if (old_port != guest_port) {
    SteamNet::Get().SetTransportPort(this, old_port, guest_port);
  }
}

void SteamTransport::NotifySteamRead() {
  if (!event_select_active_.load()) {
    return;
  }
  if (!(event_flags_.load() & X_FD_READ)) {
    return;
  }
  if (!event_read_armed_.exchange(false)) {
    return;
  }
  std::function<void()> signal;
  {
    std::lock_guard<std::mutex> lock(event_mutex_);
    signal = event_signal_;
  }
  if (signal) {
    signal();
  }
}

bool SteamTransport::HasPendingRead() const {
  const uint16_t port = guest_port_.load();
  if (!port) {
    return false;
  }
  return SteamNet::Get().HasPendingRead(port);
}

bool SteamTransport::NeedsPolling() const {
  return SteamNet::Get().IsInitialized();
}

bool SteamTransport::Open(int af, int type, int protocol) {
  datagram_ = type == XSocket::X_SOCK_DGRAM;
  return host_.Open(af, type, protocol);
}

int SteamTransport::Close() {
  UnregisterPort();
  return host_.Close();
}

int SteamTransport::GetOption(int level, int optname, void* value,
                              socklen_t* len) {
  return host_.GetOption(level, optname, value, len);
}

int SteamTransport::SetOption(int level, int optname, const void* value,
                              socklen_t len) {
  return host_.SetOption(level, optname, value, len);
}

int SteamTransport::IOControl(uint32_t cmd, uint32_t* arg_ptr) {
  return host_.IOControl(cmd, arg_ptr);
}

int SteamTransport::EventSelect(uint64_t native_event_handle, uint32_t flags,
                                std::function<void()> signal) {
  const int ret = host_.EventSelect(native_event_handle, flags, signal);
  if (ret != X_ERROR_SUCCESS) {
    return ret;
  }

  {
    std::lock_guard<std::mutex> lock(event_mutex_);
    event_signal_ = signal;
  }
  event_flags_.store(flags);
  event_read_armed_.store(true);
  event_select_active_.store((flags & X_FD_READ) != 0);

  if ((flags & X_FD_READ) && HasPendingRead()) {
    NotifySteamRead();
  }

  return ret;
}

void SteamTransport::EventReset() {
  event_read_armed_.store(true);
  host_.EventReset();
}

int SteamTransport::Bind(const sockaddr* addr, socklen_t len) {
  return host_.Bind(addr, len);
}

int SteamTransport::Connect(const sockaddr* addr) {
  const int ret = host_.Connect(addr);
  if (ret == X_ERROR_SUCCESS && addr) {
    peer_len_ = std::min<socklen_t>(sizeof(peer_), sizeof(sockaddr_in));
    std::memcpy(&peer_, addr, peer_len_);
    has_peer_ = true;

    const auto* peer_in = reinterpret_cast<const sockaddr_in*>(&peer_);
    if (peer_in->sin_family == AF_INET) {
      const uint32_t peer_ip = peer_in->sin_addr.s_addr;
      const uint64_t steam_id = XLiveAPI::GetSteamIDForIP(peer_ip);
      if (steam_id) {
        steam_connection_id_ = steam_id;
        connected_via_steam_ = true;
        XELOGNETD("SteamTransport: Connected via Steam peer {}",
                  steam_id);
      } else {
        in_addr addr_in = {};
        addr_in.s_addr = peer_ip;
        XELOGNETD("SteamTransport: Could not resolve SteamID for IP {}",
                  ip_to_string(addr_in));
        connected_via_steam_ = false;
        steam_connection_id_ = 0;
      }
    }
  }
  return ret;
}

int SteamTransport::Listen(int backlog) { return host_.Listen(backlog); }

std::unique_ptr<SocketTransport> SteamTransport::Accept(sockaddr* addr,
                                                        socklen_t* len) {
  return host_.Accept(addr, len);
}

int SteamTransport::Shutdown(int how) { return host_.Shutdown(how); }

int SteamTransport::GetPeerName(sockaddr* addr, socklen_t* len) {
  return host_.GetPeerName(addr, len);
}

int SteamTransport::GetSockName(sockaddr* addr, socklen_t* len) {
  return host_.GetSockName(addr, len);
}

uint16_t SteamTransport::GetBoundPort() const { return host_.GetBoundPort(); }

uint16_t SteamTransport::EffectiveGuestPort() const {
  const uint16_t port = guest_port_.load();
  return port ? port : host_.GetBoundPort();
}

// Send data via Steam. Works for both connected datagram (UDP) and stream
// (TCP) sockets: if the peer resolved to a SteamID, the payload goes over
// Steam Networking Messages; otherwise the host socket is used as fallback.
int SteamTransport::SendSteam(const uint8_t* buf, uint32_t len) {
  if (connected_via_steam_ && steam_connection_id_) {
    const auto* peer_in = reinterpret_cast<const sockaddr_in*>(&peer_);
    uint16_t dst_port = EffectiveGuestPort();
    if (has_peer_ && peer_in->sin_family == AF_INET && peer_in->sin_port) {
      dst_port = ntohs(peer_in->sin_port);
    }

    if (SteamNet::Get().SendToPeer(steam_connection_id_, dst_port,
                                   EffectiveGuestPort(), buf, len)) {
      return static_cast<int>(len);
    }
    return X_SOCKET_ERROR;
  }

  return host_.Send(buf, len);
}

// Pop a datagram/stream chunk received from a Steam peer.
bool SteamTransport::PopSteamDatagram(uint8_t* buf, uint32_t len,
                                      sockaddr* from,
                                      socklen_t* from_len, int* result) {
  const uint16_t port = guest_port_.load();
  if (!port) {
    return false;
  }

  SteamDatagram datagram;
  if (!SteamNet::Get().PopDatagram(port, &datagram)) {
    return false;
  }

  if (datagram.data.size() > len && datagram_) {
    XSocket::XWSASetLastError(X_WSA_ERROR::X_WSAEMSGSIZE);
    *result = X_SOCKET_ERROR;
    return true;
  }

  const size_t copy_len =
      std::min<size_t>(len, datagram.data.size());
  if (copy_len) {
    std::memcpy(buf, datagram.data.data(), copy_len);
  }

  if (from) {
    sockaddr_in sa = {};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = datagram.src_ip;
    sa.sin_port = datagram.src_port;
    std::memcpy(from, &sa, sizeof(sa));
    if (from_len) {
      *from_len = sizeof(sa);
    }
  }

  *result = static_cast<int>(copy_len);
  return true;
}

int SteamTransport::Recv(uint8_t* buf, uint32_t len) {
  int result = 0;
  if (PopSteamDatagram(buf, len, nullptr, nullptr, &result)) {
    return result;
  }
  return host_.Recv(buf, len);
}

int SteamTransport::RecvFrom(uint8_t* buf, uint32_t len, sockaddr* from,
                             socklen_t* from_len) {
  int result = 0;
  if (PopSteamDatagram(buf, len, from, from_len, &result)) {
    return result;
  }
  return host_.RecvFrom(buf, len, from, from_len);
}

int SteamTransport::Send(const uint8_t* buf, uint32_t len) {
  return SendSteam(buf, len);
}

int SteamTransport::SendTo(const uint8_t* buf, uint32_t len, const sockaddr* to,
                           socklen_t to_len) {
  if (to && to_len >= sizeof(sockaddr_in)) {
    const auto* to_in = reinterpret_cast<const sockaddr_in*>(to);
    if (to_in->sin_family == AF_INET) {
      const uint32_t peer_ip = to_in->sin_addr.s_addr;
      const uint64_t steam_id = XLiveAPI::GetSteamIDForIP(peer_ip);
      if (steam_id &&
          SteamNet::Get().SendToPeer(steam_id, ntohs(to_in->sin_port),
                                     EffectiveGuestPort(), buf, len)) {
        return static_cast<int>(len);
      }
    }
  }

  return host_.SendTo(buf, len, to, to_len);
}

int SteamTransport::SendBuffers(const std::vector<HostBuffer>& buffers,
                                const sockaddr* to, int to_len,
                                uint32_t* bytes_sent) {
  uint32_t total = 0;
  for (const HostBuffer& buffer : buffers) {
    total += buffer.len;
  }

  std::vector<uint8_t> combined(total);
  uint32_t offset = 0;
  for (const HostBuffer& buffer : buffers) {
    if (buffer.len) {
      std::memcpy(combined.data() + offset, buffer.data, buffer.len);
      offset += buffer.len;
    }
  }

  const int result =
      to ? SendTo(combined.data(), total, to, static_cast<socklen_t>(to_len))
         : Send(combined.data(), total);

  if (result < 0) {
    return X_SOCKET_ERROR;
  }

  if (bytes_sent) {
    *bytes_sent = static_cast<uint32_t>(result);
  }
  return X_ERROR_SUCCESS;
}

int SteamTransport::ReceiveBuffer(const HostBuffer& buffer, sockaddr* from,
                                  int* from_len, uint32_t* bytes_received,
                                  uint32_t* flags) {
  int result = 0;
  socklen_t slen = from_len ? static_cast<socklen_t>(*from_len) : 0;
  if (PopSteamDatagram(reinterpret_cast<uint8_t*>(buffer.data), buffer.len,
                       from, from_len ? &slen : nullptr, &result)) {
    if (result == X_SOCKET_ERROR) {
      return X_SOCKET_ERROR;
    }
    if (from_len) {
      *from_len = static_cast<int>(slen);
    }
    if (bytes_received) {
      *bytes_received = static_cast<uint32_t>(result);
    }
    if (flags) {
      *flags = 0;
    }
    return X_ERROR_SUCCESS;
  }
  return host_.ReceiveBuffer(buffer, from, from_len, bytes_received, flags);
}

int SteamTransport::Select(bool write, long timeout_us) {
  if (!write && HasPendingRead()) {
    return 1;
  }
  return host_.Select(write, timeout_us);
}

}  // namespace kernel
}  // namespace xe
