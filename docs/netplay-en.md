<p align="center">
  <img src="../assets/netplay.svg" width="100%" alt="Xenia Canary Netplay / Xbox 360 / Steam P2P">
</p>

<p align="center">
  <a href="https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Davuksl/xenia-canary-netplay-steamp2p?style=flat-square&amp;color=abed69&amp;label=Release"></a>
  <img alt="Windows x64" src="https://img.shields.io/badge/Windows-x64-68dfc4?style=flat-square">
  <img alt="Direct3D 12 and Vulkan" src="https://img.shields.io/badge/Direct3D%2012-Vulkan-68dfc4?style=flat-square">
</p>

# Play Xbox 360 games with a friend

[Download for Windows x64](https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/download/v1.0.0/Xenia-Canary-Netplay-v1.0.0-Windows-x64.zip) / [Release notes](https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/latest) / [Public lobbies](https://xenia-webservices-6cww.onrender.com/) / [Project overview](../README.md)

Xenia Web Services lists sessions. Steam P2P carries game traffic when Steam is available and the server supplies peer IDs. Direct UDP may be used as a fallback. Join through the game's multiplayer menu.

## Set up both PCs

1. Install the same build on both PCs. Extract the full ZIP into a writable folder. Keep `steam_net` beside `xenia_canary_netplay.exe`.
2. Sign in to separate Steam accounts. Leave Steam running and open Xenia directly. On Windows, Xenia checks your Steam account for Spacewar (App ID 480) at startup. If Steam reports a missing license, Xenia opens the Steam installation prompt. Confirm it in Steam, then restart Xenia.
3. Use separate Xbox Live-enabled Xenia profiles and the same game and title update.
4. In **Netplay > Settings**, choose **Xbox Live** and the same API address. The public server is `https://xenia-webservices-6cww.onrender.com/`.
5. With the game running, check **Netplay > Status** for API connectivity and **Steam: Connected**. Zero peers is normal before traffic starts.

## Host and join

**Host:** Create a searchable online lobby with an open slot. Disable friends-only access for the first test and stay in the lobby.

**Guest:** Choose the same game mode, refresh the session list and select the host. For Minecraft mini-games, both players should pick the same mini-game. A Steam overlay invite is unnecessary.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| Steam unavailable | Restart Steam before Xenia. Check for both `xenia-steam-net-broker.exe` and `steam_api64.dll` in `steam_net`. |
| Lobby disappears | Check that both PCs run the same release, then have the host create a new lobby. |
| No matching lobby | Check the game update, mode, slots and API address. Check the public lobby list if applicable. |
| Joining stalls | Check Steam status on both PCs. Self-hosters should update [Xenia Web Services](https://github.com/Davuksl/Xenia-WebServices) for Steam ID support. |

[Report a networking bug](https://github.com/Davuksl/xenia-canary-netplay-steamp2p/issues/new?template=netplay.yml). Remove IP addresses, Steam IDs, XUIDs and personal paths from logs.

## Automatic updates

The Windows build checks GitHub when Xenia starts. It downloads the latest compatible release in the background, verifies its SHA-256 digest and installs the emulator and Steam helper after you close Xenia. Your next launch uses the new build. Backups are in `canary_netplay_old`. To opt out, set `auto_check_updates = false` under `[General]`. Renamed executables use manual updates.
