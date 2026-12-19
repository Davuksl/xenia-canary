/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/kernel/steam_net.h"

#include "xenia/base/platform.h"

#if defined(XE_PLATFORM_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "xenia/kernel/steam_net_broker_protocol.h"
#elif defined(XE_ENABLE_STEAMWORKS)
#include "steam/steam_api.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <random>
#include <string>

#include "xenia/base/byte_order.h"
#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/kernel/XLiveAPI.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xam/user_profile.h"
#include "xenia/kernel/xsession.h"
#include "xenia/kernel/steam_transport.h"
#include "xenia/kernel/util/shim_utils.h"

namespace xe {
namespace kernel {

namespace {

constexpr int kSteamChannel = 0;
constexpr uint32_t kSteamPacketMagic = 0x31534E58;  // "XNS1"
constexpr size_t kSteamPacketHeaderSize = 12;
constexpr size_t kMaxQueuedDatagramsPerPort = 512;

// Port zero is reserved for Steam control messages, never delivered to XNet.
struct JoinProbe {
  uint64_t session;
  uint64_t nonce;
  uint32_t magic;
  uint32_t reply;
};
constexpr uint32_t kJoinProbeMagic = 0x31504A58;
static_assert(sizeof(JoinProbe) == 24);

struct SteamPacketHeader {
  uint32_t magic;
  uint16_t dst_port;  // Host byte order guest port.
  uint16_t src_port;  // Host byte order guest port.
  uint32_t src_ip;    // Fallback source address (network order).
};
static_assert(sizeof(SteamPacketHeader) == kSteamPacketHeaderSize);

}  // namespace

struct SteamNet::Impl {
  enum class State { NotInitialized, Initialized, Failed };

  struct Callbacks;

  std::mutex lifecycle_mutex;
  std::mutex data_mutex;
  std::atomic<State> state{State::NotInitialized};

#if defined(XE_ENABLE_STEAMWORKS) && !defined(XE_PLATFORM_WIN32)
  ISteamNetworkingMessages* messages = nullptr;
  std::unique_ptr<Callbacks> callbacks;
#endif

  std::thread pump_thread;
  std::atomic<bool> stop{false};
  uint64_t local_steam_id = 0;
  std::atomic<size_t> peer_count{0};
  uint32_t unbound_drops = 0;
  uint32_t queue_drops = 0;
  uint32_t consumed = 0;
  std::set<uint64_t> peers;
  std::unordered_map<uint16_t, std::deque<SteamDatagram>> inboxes;
  std::unordered_map<uint16_t, std::vector<SteamTransport*>> listeners;

  void PumpLoop();
  void HandleMessage(uint64_t sender, const uint8_t* data, size_t len);
  void Deliver(uint16_t dst_port, SteamDatagram&& datagram);
#if defined(XE_PLATFORM_WIN32)
  SOCKET socket = INVALID_SOCKET;
  HANDLE broker_process = nullptr;
  uint64_t broker_token = 0;
  std::mutex send_mutex;
  std::atomic<uint64_t> ready_peer{0};
  std::atomic<uint64_t> warming_host{0};
  std::atomic<uint64_t> acknowledged{0};
  std::atomic<bool> lookup_pending{false};
  std::mutex warm_mutex;
  uint64_t invited_host = 0;
  uint64_t invited_session = 0;
  uint64_t invite_deadline = 0;
  bool SendBrokerPacket(const void* data, size_t length);
#endif
};

#if defined(XE_ENABLE_STEAMWORKS) && !defined(XE_PLATFORM_WIN32)
struct SteamNet::Impl::Callbacks {
  explicit Callbacks(Impl* impl) : impl_(impl) {}

  STEAM_CALLBACK(Callbacks, OnSessionRequest,
                SteamNetworkingMessagesSessionRequest_t);
  STEAM_CALLBACK(Callbacks, OnSessionFailed,
                SteamNetworkingMessagesSessionFailed_t);

  Impl* impl_;
};

void SteamNet::Impl::Callbacks::OnSessionRequest(
    SteamNetworkingMessagesSessionRequest_t* param) {
  if (ISteamNetworkingMessages* messages = SteamNetworkingMessages()) {
    const uint64_t peer = param->m_identityRemote.GetSteamID64();
    messages->AcceptSessionWithUser(param->m_identityRemote);
    XELOGNETD("SteamNet: Accepted session request from {}", peer);
  }
}

void SteamNet::Impl::Callbacks::OnSessionFailed(
    SteamNetworkingMessagesSessionFailed_t* param) {
  XELOGNETD("SteamNet: Session with {} failed (reason {})",
            param->m_info.m_identityRemote.GetSteamID64(),
            static_cast<int>(param->m_info.m_eState));
}
#endif

void SteamNet::Impl::HandleMessage(uint64_t sender, const uint8_t* data,
                                   size_t len) {
  if (!data || len < kSteamPacketHeaderSize) {
    return;
  }

  SteamPacketHeader header = {};
  std::memcpy(&header, data, sizeof(header));

  if (header.magic != kSteamPacketMagic) {
    return;
  }

#if defined(XE_PLATFORM_WIN32)
  if (!header.dst_port && !header.src_port) {
    if (!sender || len != sizeof(header) + sizeof(JoinProbe)) return;
    JoinProbe probe{};
    std::memcpy(&probe, data + sizeof(header), sizeof(probe));
    if (probe.magic != kJoinProbeMagic || !probe.session || !probe.nonce) return;
    if (probe.reply == 1 && sender == warming_host.load()) {
      acknowledged.store(probe.nonce);
      return;
    }
    if (probe.reply || !header.src_ip || !kernel_state() ||
        kernel_state()->title_id() != 0x584111F7 || lookup_pending.exchange(true)) {
      return;
    }
    // Never block the Steam pump on web services. Verify all routing data
    // against the server before acknowledging the joining Steam account.
    kernel_state()->Dispatch([this, sender, probe, ip = header.src_ip]() mutable {
      bool hosted = false;
      for (uint32_t slot = 0; slot < 4 && !hosted; ++slot) {
        auto* profile = kernel_state()->xam_state()->GetUserProfile(slot);
        if (!profile) continue;
        for (const auto& session : profile->GetOwnedSessions()) {
          if (session->IsHost() && session->IsCreated() &&
              session->GetSessionID() == probe.session) {
            hosted = true;
            break;
          }
        }
      }
      if (!hosted) {
        lookup_pending.store(false);
        return;
      }
      auto* api = kernel_state()->GetXboxLiveAPI();
      in_addr address{};
      address.s_addr = ip;
      auto player = api->FindPlayer(ip_to_string(address));
      lookup_pending.store(false);
      if (!player || !player->HasSteamID() || player->SteamID_UInt() != sender ||
          !player->MacAddress() || player->SessionID().get() != probe.session ||
          player->HostAddress() != ip_to_string(address)) {
        XELOGW("SteamNet: guest lookup did not match join probe");
        return;
      }
      {
        std::lock_guard lock(XLiveAPI::xnaddrCacheMutex);
        XLiveAPI::sessionIdCache[ip] = probe.session;
        XLiveAPI::macAddressCache[ip] = player->MacAddress();
        XLiveAPI::steamIdCache[ip] = sender;
      }
      probe.reply = 1;
      SteamNet::Get().SendToPeer(sender, 0, 0,
          reinterpret_cast<const uint8_t*>(&probe), sizeof(probe));
      XELOGI("SteamNet: guest address ready before gameplay");
    });
    return;
  }
#endif

  uint32_t src_ip = XLiveAPI::GetIPForSteamID(sender);
  if (!src_ip) {
    src_ip = header.src_ip;
  }

  SteamDatagram datagram;
  datagram.src_ip = src_ip;
  datagram.src_port = xe::byte_swap(header.src_port);
  datagram.data.assign(data + kSteamPacketHeaderSize,
                       data + len);

  Deliver(header.dst_port, std::move(datagram));
}

void SteamNet::Impl::Deliver(uint16_t dst_port, SteamDatagram&& datagram) {
  std::lock_guard<std::mutex> lock(data_mutex);

  auto inbox_it = inboxes.find(dst_port);
  if (inbox_it == inboxes.end()) {
    if (++unbound_drops == 1) {
      XELOGW("SteamNet: no listener on guest port {}", dst_port);
    }
    return;
  }

  auto& queue = inbox_it->second;
  if (queue.size() >= kMaxQueuedDatagramsPerPort) {
    ++queue_drops;
    queue.pop_front();
  }
  queue.push_back(std::move(datagram));

  auto listeners_it = listeners.find(dst_port);
  if (listeners_it != listeners.end()) {
    for (SteamTransport* transport : listeners_it->second) {
      if (transport) {
        transport->NotifySteamRead();
      }
    }
  }
}

void SteamNet::Impl::PumpLoop() {
#if defined(XE_PLATFORM_WIN32)
  auto last_hello = std::chrono::steady_clock::now();
  auto last_report = last_hello - std::chrono::seconds(5);
  steam_net_broker::Traffic previous{};
  while (!stop.load(std::memory_order_relaxed)) {
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(socket, &read_set);
    timeval timeout = {};
    timeout.tv_usec = 10000;
    const int selected = select(0, &read_set, nullptr, nullptr, &timeout);

    if (std::chrono::steady_clock::now() - last_hello >=
        std::chrono::seconds(1)) {
      steam_net_broker::Header hello = {};
      hello.magic = steam_net_broker::kMagic;
      hello.token = broker_token;
      hello.type = steam_net_broker::Type::Hello;
      SendBrokerPacket(&hello, sizeof(hello));
      last_hello = std::chrono::steady_clock::now();
    }
    if (selected <= 0 || !FD_ISSET(socket, &read_set)) {
      continue;
    }
    std::array<uint8_t, 65507> buffer = {};
    const int received = recv(socket, reinterpret_cast<char*>(buffer.data()),
                              static_cast<int>(buffer.size()), 0);
    if (received < static_cast<int>(sizeof(steam_net_broker::Header))) {
      continue;
    }
    steam_net_broker::Header header = {};
    std::memcpy(&header, buffer.data(), sizeof(header));
    if (header.magic != steam_net_broker::kMagic ||
        header.token != broker_token) {
      continue;
    }
    if (header.type == steam_net_broker::Type::Status &&
        received >= static_cast<int>(sizeof(steam_net_broker::Status))) {
      steam_net_broker::Status status = {};
      std::memcpy(&status, buffer.data(), sizeof(status));
      {
        std::lock_guard<std::mutex> lock(data_mutex);
        local_steam_id = status.local_steam_id;
        peer_count.store(status.peer_count);
      }
    } else if (header.type == steam_net_broker::Type::Ready &&
               received == sizeof(steam_net_broker::Send)) {
      steam_net_broker::Send reply{};
      std::memcpy(&reply, buffer.data(), sizeof(reply));
      ready_peer.store(reply.peer_steam_id);
    } else if (header.type == steam_net_broker::Type::Traffic &&
               received == sizeof(steam_net_broker::Traffic)) {
      steam_net_broker::Traffic stats{};
      std::memcpy(&stats, buffer.data(), sizeof(stats));
      const auto now = std::chrono::steady_clock::now();
      if (stats.failed != previous.failed ||
          ((stats.queued != previous.queued || stats.received != previous.received) &&
           now - last_report >= std::chrono::seconds(5))) {
        std::lock_guard<std::mutex> lock(data_mutex);
        XELOGI("SteamNet: connected={} queued={} received={} consumed={} "
               "unbound={} overflow={} failures={} result={} disconnect={}",
               peer_count.load(), stats.queued, stats.received, consumed,
               unbound_drops, queue_drops, stats.failed, stats.last_result,
               stats.last_disconnect);
        previous = stats;
        last_report = now;
      }
    } else if (header.type == steam_net_broker::Type::Incoming &&
               received >= static_cast<int>(sizeof(steam_net_broker::Incoming))) {
      steam_net_broker::Incoming incoming = {};
      std::memcpy(&incoming, buffer.data(), sizeof(incoming));
      const size_t payload_size = static_cast<size_t>(received) - sizeof(incoming);
      if (incoming.data_size != payload_size) {
        continue;
      }
      HandleMessage(incoming.peer_steam_id,
                    buffer.data() + sizeof(incoming), payload_size);
    }
  }
#else
  while (!stop.load(std::memory_order_relaxed)) {
#if defined(XE_ENABLE_STEAMWORKS)
    SteamAPI_RunCallbacks();

    ISteamNetworkingMessages* messages = nullptr;
    {
      std::lock_guard<std::mutex> lock(data_mutex);
      messages = this->messages;
    }

    if (messages) {
      SteamNetworkingMessage_t* received[64];
      const int count =
          messages->ReceiveMessagesOnChannel(kSteamChannel, received, 64);

      for (int i = 0; i < count; ++i) {
        SteamNetworkingMessage_t* message = received[i];
        if (!message) {
          continue;
        }

        const uint64_t sender = message->m_identityPeer.GetSteamID64();
        if (sender) {
          {
            std::lock_guard<std::mutex> lock(data_mutex);
            peers.insert(sender);
          }
          HandleMessage(sender,
                        reinterpret_cast<const uint8_t*>(message->m_pData),
                        static_cast<size_t>(message->m_cbSize));
        }

        message->Release();
      }
    }
#endif

    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
#endif
}

#if defined(XE_PLATFORM_WIN32)
bool SteamNet::Impl::SendBrokerPacket(const void* data, size_t length) {
  if (socket == INVALID_SOCKET || !data || !length ||
      length > 65507) {
    return false;
  }
  std::lock_guard<std::mutex> lock(send_mutex);
  return send(socket, static_cast<const char*>(data),
              static_cast<int>(length), 0) == static_cast<int>(length);
}
#endif

SteamNet& SteamNet::Get() {
  static SteamNet instance;
  return instance;
}

SteamNet::SteamNet() : impl_(std::make_unique<Impl>()) {}

SteamNet::~SteamNet() { Shutdown(); }

void SteamNet::Initialize() {
  auto& impl = *impl_;
  std::lock_guard<std::mutex> lifecycle_lock(impl.lifecycle_mutex);

  if (impl.state.load() == Impl::State::Initialized) {
    return;
  }

#if defined(XE_PLATFORM_WIN32)
  WSADATA winsock_data = {};
  if (WSAStartup(MAKEWORD(2, 2), &winsock_data) != 0) {
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: WSAStartup failed");
    return;
  }

  impl.socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (impl.socket == INVALID_SOCKET) {
    WSACleanup();
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: failed to create broker client socket");
    return;
  }

  // Steam may deliver a burst of queued packets when a route comes up.
  const int receive_buffer = 1024 * 1024;
  setsockopt(impl.socket, SOL_SOCKET, SO_RCVBUF,
             reinterpret_cast<const char*>(&receive_buffer), sizeof(receive_buffer));
  sockaddr_in local = {};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  local.sin_port = 0;
  if (bind(impl.socket, reinterpret_cast<const sockaddr*>(&local),
           sizeof(local)) != 0) {
    closesocket(impl.socket);
    impl.socket = INVALID_SOCKET;
    WSACleanup();
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: failed to bind broker client socket");
    return;
  }

  int local_len = sizeof(local);
  if (getsockname(impl.socket, reinterpret_cast<sockaddr*>(&local),
                  &local_len) != 0) {
    closesocket(impl.socket);
    impl.socket = INVALID_SOCKET;
    WSACleanup();
    impl.state.store(Impl::State::Failed);
    return;
  }

  std::random_device random;
  impl.broker_token = (uint64_t(random()) << 32) ^ random() ^
                      GetTickCount64() ^ GetCurrentProcessId();
  if (!impl.broker_token) {
    impl.broker_token = 1;
  }

  wchar_t module_path[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, module_path, MAX_PATH);
  const std::filesystem::path broker_path =
      std::filesystem::path(module_path).parent_path() / L"steam_net" /
      L"xenia-steam-net-broker.exe";
  const std::wstring command_line =
      L"\"" + broker_path.wstring() + L"\" " +
      std::to_wstring(impl.broker_token) + L" " +
      std::to_wstring(ntohs(local.sin_port)) + L" " +
      std::to_wstring(GetCurrentProcessId());
  STARTUPINFOW startup_info = {};
  startup_info.cb = sizeof(startup_info);
  PROCESS_INFORMATION process_info = {};
  std::vector<wchar_t> writable_command_line(command_line.begin(),
                                              command_line.end());
  writable_command_line.push_back(L'\0');
  if (!CreateProcessW(broker_path.c_str(), writable_command_line.data(),
                      nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                      broker_path.parent_path().c_str(), &startup_info,
                      &process_info)) {
    closesocket(impl.socket);
    impl.socket = INVALID_SOCKET;
    WSACleanup();
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: could not start helper '{}' (error {})",
           broker_path.string(), GetLastError());
    return;
  }
  CloseHandle(process_info.hThread);
  impl.broker_process = process_info.hProcess;

  DWORD timeout = 100;
  setsockopt(impl.socket, SOL_SOCKET, SO_RCVTIMEO,
             reinterpret_cast<const char*>(&timeout), sizeof(timeout));
  steam_net_broker::Header hello = {};
  hello.magic = steam_net_broker::kMagic;
  hello.token = impl.broker_token;
  hello.type = steam_net_broker::Type::Hello;
  bool initialized = false;
  const auto deadline = GetTickCount64() + 10000;
  while (GetTickCount64() < deadline) {
    sockaddr_in broker{};
    int broker_len = sizeof(broker);
    std::array<uint8_t, sizeof(steam_net_broker::Status)> response{};
    const int received = recvfrom(
        impl.socket, reinterpret_cast<char*>(response.data()),
        static_cast<int>(response.size()), 0,
        reinterpret_cast<sockaddr*>(&broker), &broker_len);
    if (WaitForSingleObject(impl.broker_process, 0) != WAIT_TIMEOUT) {
      DWORD code = 0;
      GetExitCodeProcess(impl.broker_process, &code);
      XELOGW("SteamNet: helper exited during startup (code {})", code);
      break;
    }
    if (received == sizeof(steam_net_broker::Status) &&
        broker.sin_family == AF_INET &&
        broker.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && broker.sin_port) {
      steam_net_broker::Status status = {};
      std::memcpy(&status, response.data(), sizeof(status));
      if (status.header.magic == steam_net_broker::kMagic &&
          status.header.token == impl.broker_token &&
          status.header.type == steam_net_broker::Type::Status &&
          status.initialized && status.local_steam_id) {
        // Only pin the socket after checking the per-launch token.
        if (connect(impl.socket, reinterpret_cast<const sockaddr*>(&broker),
                    sizeof(broker)) != 0 ||
            !impl.SendBrokerPacket(&hello, sizeof(hello))) {
          XELOGW("SteamNet: local handshake failed ({})", WSAGetLastError());
          break;
        }
        XELOGI("SteamNet: helper listening on loopback port {}", ntohs(broker.sin_port));
        impl.local_steam_id = status.local_steam_id;
        impl.peer_count.store(status.peer_count);
        initialized = true;
        break;
      }
    }
  }
  if (!initialized) {
    impl.stop.store(true);
    steam_net_broker::Header shutdown = {};
    shutdown.magic = steam_net_broker::kMagic;
    shutdown.token = impl.broker_token;
    shutdown.type = steam_net_broker::Type::Stop;
    impl.SendBrokerPacket(&shutdown, sizeof(shutdown));
    WaitForSingleObject(impl.broker_process, 2000);
    CloseHandle(impl.broker_process);
    impl.broker_process = nullptr;
    closesocket(impl.socket);
    impl.socket = INVALID_SOCKET;
    WSACleanup();
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: helper did not initialize Steamworks");
    return;
  }

  impl.stop.store(false);
  impl.pump_thread = std::thread([&impl] { impl.PumpLoop(); });
  impl.state.store(Impl::State::Initialized);
  XELOGI("SteamNet: connected to isolated helper with SteamID {} (appId 480)",
         impl.local_steam_id);
#elif defined(XE_ENABLE_STEAMWORKS)
  SteamErrMsg error_message = {};
  const ESteamAPIInitResult init_result = SteamAPI_InitEx(&error_message);
  if (init_result != k_ESteamAPIInitResult_OK) {
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: SteamAPI_InitEx failed ({}): {}", (int)init_result,
           error_message);
    return;
  }

  ISteamNetworkingMessages* messages = SteamNetworkingMessages();
  ISteamUser* user = SteamUser();
  if (!messages || !user) {
    SteamAPI_Shutdown();
    impl.state.store(Impl::State::Failed);
    XELOGW("SteamNet: required Steam interfaces unavailable");
    return;
  }

  const uint64_t local_steam_id = user->GetSteamID().ConvertToUint64();

  if (ISteamNetworkingUtils* utils = SteamNetworkingUtils()) {
    utils->InitRelayNetworkAccess();
  }

  {
    std::lock_guard<std::mutex> lock(impl.data_mutex);
    impl.messages = messages;
    impl.local_steam_id = local_steam_id;
    impl.unbound_drops = impl.queue_drops = impl.consumed = 0;
    impl.peers.clear();
    impl.callbacks = std::make_unique<Impl::Callbacks>(&impl);
  }

  impl.stop.store(false);
  impl.pump_thread = std::thread([&impl] { impl.PumpLoop(); });
  impl.state.store(Impl::State::Initialized);

  XELOGI("SteamNet: Initialized with SteamID {} (appId 480)", local_steam_id);
#else
  impl.state.store(Impl::State::Failed);
  XELOGW("SteamNet: Steamworks support is not enabled in this build");
#endif
}

void SteamNet::Shutdown() {
  auto& impl = *impl_;
  std::lock_guard<std::mutex> lifecycle_lock(impl.lifecycle_mutex);

  if (impl.state.load() != Impl::State::Initialized) {
    return;
  }

  impl.state.store(Impl::State::NotInitialized);
  impl.stop.store(true);

#if defined(XE_PLATFORM_WIN32)
  if (impl.socket != INVALID_SOCKET) {
    steam_net_broker::Header shutdown = {};
    shutdown.magic = steam_net_broker::kMagic;
    shutdown.token = impl.broker_token;
    shutdown.type = steam_net_broker::Type::Stop;
    impl.SendBrokerPacket(&shutdown, sizeof(shutdown));
  }
#endif

  if (impl.pump_thread.joinable()) {
    impl.pump_thread.join();
  }

#if defined(XE_PLATFORM_WIN32)
  if (impl.broker_process) {
    if (WaitForSingleObject(impl.broker_process, 3000) == WAIT_TIMEOUT) {
      TerminateProcess(impl.broker_process, 0);
      WaitForSingleObject(impl.broker_process, 1000);
    }
    CloseHandle(impl.broker_process);
    impl.broker_process = nullptr;
  }
  if (impl.socket != INVALID_SOCKET) {
    closesocket(impl.socket);
    impl.socket = INVALID_SOCKET;
    WSACleanup();
  }
  {
    std::lock_guard<std::mutex> lock(impl.data_mutex);
    impl.local_steam_id = 0;
    impl.peer_count.store(0);
    impl.unbound_drops = impl.queue_drops = impl.consumed = 0;
    impl.peers.clear();
    impl.inboxes.clear();
    impl.listeners.clear();
  }
#elif defined(XE_ENABLE_STEAMWORKS)
  {
    std::lock_guard<std::mutex> lock(impl.data_mutex);
    impl.callbacks.reset();
    impl.messages = nullptr;
    impl.local_steam_id = 0;
    impl.unbound_drops = impl.queue_drops = impl.consumed = 0;
    impl.peers.clear();
    impl.inboxes.clear();
    impl.listeners.clear();
  }
  SteamAPI_Shutdown();
#endif
}

bool SteamNet::IsInitialized() const {
  return impl_->state.load() == Impl::State::Initialized;
}

bool SteamNet::IsFailed() const {
  return impl_->state.load() == Impl::State::Failed;
}

uint64_t SteamNet::GetLocalSteamID() const {
  std::lock_guard<std::mutex> lock(impl_->data_mutex);
  return impl_->local_steam_id;
}

size_t SteamNet::GetActivePeerCount() const {
#if defined(XE_PLATFORM_WIN32)
  return impl_->peer_count.load();
#else
  std::lock_guard<std::mutex> lock(impl_->data_mutex);
  return impl_->peers.size();
#endif
}

bool SteamNet::PreparePeer(uint64_t steam_id) {
#if defined(XE_PLATFORM_WIN32)
  if (!IsInitialized() || !steam_id || steam_id == GetLocalSteamID()) {
    return true;
  }
  steam_net_broker::Send request{};
  request.header.magic = steam_net_broker::kMagic;
  request.header.token = impl_->broker_token;
  request.header.type = steam_net_broker::Type::Prepare;
  request.peer_steam_id = steam_id;
  impl_->ready_peer.store(0);
  // Start the route before returning the invite to the title. Poll locally.
  for (int i = 0; i < 80 && IsInitialized(); ++i) {
    request.header.reserved[0] = i % 20 == 0;
    if (!impl_->SendBrokerPacket(&request, sizeof(request))) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (impl_->ready_peer.load() == steam_id) {
      XELOGI("SteamNet: host route ready after {} polls", i + 1);
      return true;
    }
  }
  XELOGW("SteamNet: host route unavailable before join");
  return false;
#else
  return true;
#endif
}

bool SteamNet::ConsumeInviteWarmup(uint64_t steam_id, uint64_t session_id) {
#if defined(XE_PLATFORM_WIN32)
  std::lock_guard lock(impl_->warm_mutex);
  const bool ready = steam_id && impl_->invited_host == steam_id &&
                     impl_->invited_session == session_id &&
                     GetTickCount64() < impl_->invite_deadline;
  impl_->invite_deadline = 0;
  return ready;
#else
  return false;
#endif
}

void SteamNet::WarmHost(uint64_t steam_id, uint64_t session_id, bool from_invite) {
#if defined(XE_PLATFORM_WIN32)
  if (!IsInitialized() || !steam_id || steam_id == GetLocalSteamID()) return;
  std::lock_guard lock(impl_->warm_mutex);
  impl_->invite_deadline = 0;
  const JoinProbe probe{session_id, GetTickCount64(), kJoinProbeMagic, 0};
  impl_->acknowledged.store(0);
  impl_->warming_host.store(steam_id);
  if (SendToPeer(steam_id, 0, 0, reinterpret_cast<const uint8_t*>(&probe),
                 sizeof(probe))) {
    for (int i = 0; i < 80 && IsInitialized(); ++i) {
      if (impl_->acknowledged.load() == probe.nonce) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }
  impl_->warming_host.store(0);
  // A direct invite already waited for the host, including legacy hosts
  // without probe support. Do not wait again when the game creates its session.
  if (from_invite) {
    impl_->invited_host = steam_id;
    impl_->invited_session = session_id;
    impl_->invite_deadline = GetTickCount64() + 30000;
  }
  XELOGI("SteamNet: guest lookup acknowledged={} elapsed={}ms",
         impl_->acknowledged.load() == probe.nonce, GetTickCount64() - probe.nonce);
#endif
}

bool SteamNet::SendToPeer(uint64_t steam_id, uint16_t dst_port,
                          uint16_t src_port, const uint8_t* data, size_t len) {
#if defined(XE_PLATFORM_WIN32)
  if ((!data && len) || len > 65000 ||
      impl_->state.load() != Impl::State::Initialized || !steam_id ||
      steam_id == GetLocalSteamID()) {
    return false;
  }
  std::vector<uint8_t> packet(sizeof(steam_net_broker::Send) + len);
  steam_net_broker::Send request = {};
  request.header.magic = steam_net_broker::kMagic;
  request.header.token = impl_->broker_token;
  request.header.type = steam_net_broker::Type::Send;
  request.peer_steam_id = steam_id;
  request.dst_port = dst_port;
  request.src_port = src_port;
  request.data_size = static_cast<uint32_t>(len);
  if (kernel_state() && kernel_state()->GetXboxLiveAPI()) {
    request.src_ip = kernel_state()->GetXboxLiveAPI()->OnlineIP().sin_addr.s_addr;
  }
  std::memcpy(packet.data(), &request, sizeof(request));
  if (len) {
    std::memcpy(packet.data() + sizeof(request), data, len);
  }
  return impl_->SendBrokerPacket(packet.data(), packet.size());
#elif defined(XE_ENABLE_STEAMWORKS)
  if (!data && len) {
    return false;
  }

  std::lock_guard<std::mutex> lock(impl_->data_mutex);
  if (impl_->state.load() != Impl::State::Initialized ||
      !impl_->messages || !steam_id || steam_id == impl_->local_steam_id) {
    return false;
  }

  if (len + kSteamPacketHeaderSize >
      static_cast<size_t>(k_cbMaxSteamNetworkingSocketsMessageSizeSend)) {
    return false;
  }

  std::vector<uint8_t> buffer(kSteamPacketHeaderSize + len);
  SteamPacketHeader header = {};
  header.magic = kSteamPacketMagic;
  header.dst_port = dst_port;
  header.src_port = src_port;
  // Fallback source address for peers that don't know our guest IP yet.
  if (kernel_state() && kernel_state()->GetXboxLiveAPI()) {
    header.src_ip = kernel_state()->GetXboxLiveAPI()->OnlineIP().sin_addr.s_addr;
  }
  std::memcpy(buffer.data(), &header, sizeof(header));
  if (len) {
    std::memcpy(buffer.data() + kSteamPacketHeaderSize, data, len);
  }

  SteamNetworkingIdentity identity;
  identity.Clear();
  identity.SetSteamID64(steam_id);

  const EResult result = impl_->messages->SendMessageToUser(
      identity, buffer.data(), static_cast<uint32>(buffer.size()),
      k_nSteamNetworkingSend_UnreliableNoNagle |
          k_nSteamNetworkingSend_AutoRestartBrokenSession,
      kSteamChannel);

  if (result == k_EResultOK) {
    impl_->peers.insert(steam_id);
    return true;
  }

  XELOGNETD("SteamNet: SendMessageToUser to {} failed with EResult {}", steam_id,
            static_cast<int>(result));
  return false;
#else
  return false;
#endif
}

void SteamNet::SetTransportPort(SteamTransport* transport, uint16_t old_port,
                                uint16_t new_port) {
  std::lock_guard<std::mutex> lock(impl_->data_mutex);

  if (old_port) {
    auto it = impl_->listeners.find(old_port);
    if (it != impl_->listeners.end()) {
      auto& list = it->second;
      list.erase(std::remove(list.begin(), list.end(), transport), list.end());
      if (list.empty()) {
        impl_->listeners.erase(it);
        impl_->inboxes.erase(old_port);
      }
    }
  }

  if (new_port) {
    auto& list = impl_->listeners[new_port];
    if (std::find(list.begin(), list.end(), transport) == list.end()) {
      list.push_back(transport);
    }
    impl_->inboxes.try_emplace(new_port);
  }
}

bool SteamNet::HasPendingRead(uint16_t port) const {
  std::lock_guard<std::mutex> lock(impl_->data_mutex);
  auto it = impl_->inboxes.find(port);
  return it != impl_->inboxes.end() && !it->second.empty();
}

bool SteamNet::PopDatagram(uint16_t port, SteamDatagram* out) {
  std::lock_guard<std::mutex> lock(impl_->data_mutex);
  auto it = impl_->inboxes.find(port);
  if (it == impl_->inboxes.end() || it->second.empty()) {
    return false;
  }
  ++impl_->consumed;
  *out = std::move(it->second.front());
  it->second.pop_front();
  return true;
}

}  // namespace kernel
}  // namespace xe
