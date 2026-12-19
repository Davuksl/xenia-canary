/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <string>

#include <steam/steam_api.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <thread>
#include <vector>

#include "xenia/kernel/steam_net_broker_protocol.h"

namespace {

using xe::kernel::steam_net_broker::Header;
using xe::kernel::steam_net_broker::Incoming;
using xe::kernel::steam_net_broker::Send;
using xe::kernel::steam_net_broker::Status;
using xe::kernel::steam_net_broker::SteamPacketHeader;
using xe::kernel::steam_net_broker::Type;

constexpr size_t kMaxDatagramSize = 65507;

class SessionCallbacks {
 public:
  xe::kernel::steam_net_broker::Traffic traffic{};
  STEAM_CALLBACK(SessionCallbacks, OnSessionRequest,
                 SteamNetworkingMessagesSessionRequest_t);
  STEAM_CALLBACK(SessionCallbacks, OnSessionFailed,
                 SteamNetworkingMessagesSessionFailed_t);
};

void SessionCallbacks::OnSessionRequest(
    SteamNetworkingMessagesSessionRequest_t* event) {
  if (ISteamNetworkingMessages* messages = SteamNetworkingMessages()) {
    messages->AcceptSessionWithUser(event->m_identityRemote);
  }
}

void SessionCallbacks::OnSessionFailed(
    SteamNetworkingMessagesSessionFailed_t* event) {
  traffic.last_disconnect = event->m_info.m_eEndReason;
  ++traffic.failed;
}

Header MakeHeader(uint64_t token, Type type) {
  Header header = {};
  header.magic = xe::kernel::steam_net_broker::kMagic;
  header.token = token;
  header.type = type;
  return header;
}

bool SendStatus(SOCKET socket, const sockaddr_in& client, uint64_t token,
                uint64_t steam_id, size_t peer_count) {
  Status status = {};
  status.header = MakeHeader(token, Type::Status);
  status.local_steam_id = steam_id;
  status.peer_count = static_cast<uint32_t>(peer_count);
  status.initialized = steam_id ? 1 : 0;
  return sendto(socket, reinterpret_cast<const char*>(&status), sizeof(status),
                0, reinterpret_cast<const sockaddr*>(&client),
                sizeof(client)) == sizeof(status);
}

// A failed Steam connection does not establish that the account lacks 480.
bool MissingLicense(std::string error) {
  std::transform(error.begin(), error.end(), error.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return error.find("no license") != std::string::npos ||
         error.find("does not have a license") != std::string::npos ||
         error.find("not subscribed") != std::string::npos;
}

int CheckSpacewar() {
  SteamErrMsg error{};
  const auto result = SteamAPI_InitEx(&error);
  if (result == k_ESteamAPIInitResult_OK) {
    auto* apps = SteamApps();
    auto* user = SteamUser();
    const bool online = apps && user && user->BLoggedOn();
    const bool owned = online && apps->BIsSubscribedApp(480);
    SteamAPI_Shutdown();
    if (!online || owned) {
      return owned ? 0 : 3;
    }
  } else if (result != k_ESteamAPIInitResult_FailedGeneric ||
             !MissingLicense(error)) {
    return 3;
  }

  const auto launched = ShellExecuteW(nullptr, L"open", L"steam://install/480",
                                      nullptr, nullptr, SW_SHOWNORMAL);
  return reinterpret_cast<INT_PTR>(launched) > 32 ? 10 : 11;
}

int RunBroker(uint64_t token, uint16_t client_port, HANDLE parent) {
  WSADATA winsock_data = {};
  if (WSAStartup(MAKEWORD(2, 2), &winsock_data) != 0) {
    return 2;
  }

  SteamErrMsg error_message = {};
  if (SteamAPI_InitEx(&error_message) != k_ESteamAPIInitResult_OK) {
    WSACleanup();
    return 3;
  }

  ISteamNetworkingMessages* messages = SteamNetworkingMessages();
  ISteamUser* user = SteamUser();
  if (!messages || !user) {
    SteamAPI_Shutdown();
    WSACleanup();
    return 4;
  }

  const uint64_t local_steam_id = user->GetSteamID().ConvertToUint64();
  SessionCallbacks callbacks;
  callbacks.traffic.header = MakeHeader(token, Type::Traffic);
  if (ISteamNetworkingUtils* utils = SteamNetworkingUtils()) {
    utils->InitRelayNetworkAccess();
  }

  SOCKET socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (socket == INVALID_SOCKET) {
    SteamAPI_Shutdown();
    WSACleanup();
    return 5;
  }

  // Absorb bursts while Steam is negotiating a route or running callbacks.
  const int receive_buffer = 1024 * 1024;
  setsockopt(socket, SOL_SOCKET, SO_RCVBUF,
             reinterpret_cast<const char*>(&receive_buffer), sizeof(receive_buffer));
  sockaddr_in local = {};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  local.sin_port = 0;  // Let Windows select an available, non-reserved port.
  if (bind(socket, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) !=
      0) {
    closesocket(socket);
    SteamAPI_Shutdown();
    WSACleanup();
    return 6;
  }

  sockaddr_in client = {};
  client.sin_family = AF_INET;
  client.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  client.sin_port = htons(client_port);
  std::set<uint64_t> peers;
  bool client_connected = false;
  bool running = true;
  std::array<char, kMaxDatagramSize> buffer = {};

  // Announce our endpoint to the parent until its authenticated Hello arrives.
  const auto started = GetTickCount64();
  auto announce_at = started;
  while (running && WaitForSingleObject(parent, 0) == WAIT_TIMEOUT) {
    if (!client_connected && GetTickCount64() >= announce_at) {
      if (GetTickCount64() - started >= 12000) break;
      SendStatus(socket, client, token, local_steam_id, 0);
      announce_at = GetTickCount64() + 100;
    }
    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(socket, &read_set);
    timeval timeout = {};
    timeout.tv_usec = 2000;
    const int selected = select(0, &read_set, nullptr, nullptr, &timeout);
    if (selected > 0 && FD_ISSET(socket, &read_set)) {
      sockaddr_in sender = {};
      int sender_len = sizeof(sender);
      const int received = recvfrom(
          socket, buffer.data(), static_cast<int>(buffer.size()), 0,
          reinterpret_cast<sockaddr*>(&sender), &sender_len);
      if (received >= static_cast<int>(sizeof(Header))) {
        Header header = {};
        std::memcpy(&header, buffer.data(), sizeof(header));
        if (header.magic == xe::kernel::steam_net_broker::kMagic &&
            header.token == token &&
            sender.sin_addr.s_addr == client.sin_addr.s_addr &&
            sender.sin_port == client.sin_port) {
          client_connected = true;
          if (header.type == Type::Hello) {
            size_t connected = 0;
            for (auto it = peers.begin(); it != peers.end();) {
              SteamNetworkingIdentity identity;
              identity.Clear();
              identity.SetSteamID64(*it);
              const auto state = messages->GetSessionConnectionInfo(
                  identity, nullptr, nullptr);
              if (state == k_ESteamNetworkingConnectionState_None ||
                  state == k_ESteamNetworkingConnectionState_ClosedByPeer ||
                  state == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
                it = peers.erase(it);
                continue;
              }
              connected += state == k_ESteamNetworkingConnectionState_Connected;
              ++it;
            }
            SendStatus(socket, client, token, local_steam_id, connected);
            const auto& traffic = callbacks.traffic;
            if (traffic.queued || traffic.received || traffic.failed) {
              sendto(socket, reinterpret_cast<const char*>(&traffic),
                     sizeof(traffic), 0,
                     reinterpret_cast<const sockaddr*>(&client), sizeof(client));
            }
          } else if (header.type == Type::Prepare && received == sizeof(Send)) {
            Send request{};
            std::memcpy(&request, buffer.data(), sizeof(request));
            if (request.peer_steam_id && request.peer_steam_id != local_steam_id) {
              SteamNetworkingIdentity identity;
              identity.Clear();
              identity.SetSteamID64(request.peer_steam_id);
              const auto state = messages->GetSessionConnectionInfo(
                  identity, nullptr, nullptr);
              if (state == k_ESteamNetworkingConnectionState_Connected) {
                request.header.type = Type::Ready;
                sendto(socket, reinterpret_cast<const char*>(&request),
                       sizeof(request), 0,
                       reinterpret_cast<const sockaddr*>(&client), sizeof(client));
              } else if (header.reserved[0]) {
                // Shorter than a game header, so even older peers discard it.
                if (messages->SendMessageToUser(
                        identity, &header.magic, sizeof(header.magic),
                        k_nSteamNetworkingSend_ReliableNoNagle |
                            k_nSteamNetworkingSend_AutoRestartBrokenSession,
                        xe::kernel::steam_net_broker::kSteamChannel) == k_EResultOK) {
                  peers.insert(request.peer_steam_id);
                }
              }
            }
          } else if (header.type == Type::Stop) {
            running = false;
          } else if (header.type == Type::Send &&
                     received >= static_cast<int>(sizeof(Send))) {
            Send request = {};
            std::memcpy(&request, buffer.data(), sizeof(request));
            const size_t payload_size = static_cast<size_t>(received) -
                                        sizeof(Send);
            if (request.data_size == payload_size && request.peer_steam_id &&
                request.peer_steam_id != local_steam_id &&
                payload_size + sizeof(SteamPacketHeader) <=
                    static_cast<size_t>(
                        k_cbMaxSteamNetworkingSocketsMessageSizeSend)) {
              std::vector<uint8_t> payload(sizeof(SteamPacketHeader) +
                                           payload_size);
              SteamPacketHeader packet_header = {};
              packet_header.magic =
                  xe::kernel::steam_net_broker::kSteamPacketMagic;
              packet_header.dst_port = request.dst_port;
              packet_header.src_port = request.src_port;
              packet_header.src_ip = request.src_ip;
              std::memcpy(payload.data(), &packet_header,
                          sizeof(packet_header));
              if (payload_size) {
                std::memcpy(payload.data() + sizeof(packet_header),
                            buffer.data() + sizeof(Send), payload_size);
              }

              SteamNetworkingIdentity identity;
              identity.Clear();
              identity.SetSteamID64(request.peer_steam_id);
              // NoDelay drops the game's handshake during Steam route setup.
              // NoNagle queues it during negotiation and flushes once ready.
              const EResult result = messages->SendMessageToUser(
                  identity, payload.data(), static_cast<uint32>(payload.size()),
                  ((!request.dst_port && !request.src_port)
                       ? k_nSteamNetworkingSend_ReliableNoNagle
                       : k_nSteamNetworkingSend_UnreliableNoNagle) |
                      k_nSteamNetworkingSend_AutoRestartBrokenSession,
                  xe::kernel::steam_net_broker::kSteamChannel);
              if (result == k_EResultOK) {
                peers.insert(request.peer_steam_id);
                ++callbacks.traffic.queued;
              } else {
                ++callbacks.traffic.failed;
                callbacks.traffic.last_result = static_cast<int32_t>(result);
              }
            }
          }
        }
      }
    }

    SteamAPI_RunCallbacks();
    SteamNetworkingMessage_t* received_messages[64] = {};
    const int message_count = messages->ReceiveMessagesOnChannel(
        xe::kernel::steam_net_broker::kSteamChannel, received_messages, 64);
    for (int i = 0; i < message_count; ++i) {
      SteamNetworkingMessage_t* message = received_messages[i];
      if (!message) {
        continue;
      }
      const uint64_t peer_id = message->m_identityPeer.GetSteamID64();
      if (peer_id) {
        ++callbacks.traffic.received;
        peers.insert(peer_id);
        messages->AcceptSessionWithUser(message->m_identityPeer);
      }
      if (client_connected && peer_id && message->m_cbSize >= 0 &&
          static_cast<size_t>(message->m_cbSize) + sizeof(Incoming) <=
              buffer.size()) {
        Incoming incoming = {};
        incoming.header = MakeHeader(token, Type::Incoming);
        incoming.peer_steam_id = peer_id;
        incoming.data_size = static_cast<uint32_t>(message->m_cbSize);
        std::memcpy(buffer.data(), &incoming, sizeof(incoming));
        if (message->m_cbSize) {
          std::memcpy(buffer.data() + sizeof(incoming), message->m_pData,
                      static_cast<size_t>(message->m_cbSize));
        }
        sendto(socket, buffer.data(),
               static_cast<int>(sizeof(incoming) + message->m_cbSize), 0,
               reinterpret_cast<const sockaddr*>(&client), sizeof(client));
      }
      message->Release();
    }
  }

  closesocket(socket);
  SteamAPI_Shutdown();
  WSACleanup();
  return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  // Keep the Steam identity confined to this helper process. The emulator
  // process never initializes Steamworks and therefore isn't assigned Steam's
  // per-game controller configuration.
  _wputenv_s(L"SteamAppId", L"480");
  _wputenv_s(L"SteamGameId", L"480");

  if (argc == 2 && std::wcscmp(argv[1], L"--check-spacewar") == 0) {
    return CheckSpacewar();
  }
  if (argc != 4) {
    return 1;
  }
  const uint64_t token = _wcstoui64(argv[1], nullptr, 10);
  const unsigned long client_port = std::wcstoul(argv[2], nullptr, 10);
  if (!token || !client_port || client_port > 65535) {
    return 1;
  }
  HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, std::wcstoul(argv[3], nullptr, 10));
  if (!parent) {
    return 7;
  }
  int result = RunBroker(token, static_cast<uint16_t>(client_port), parent);
  CloseHandle(parent);
  return result;
}
