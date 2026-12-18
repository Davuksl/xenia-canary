<p align="center">
  <img src="assets/netplay.svg" width="100%" alt="Xenia Canary Netplay / Xbox 360 / Steam P2P">
</p>

<p align="center">
  <a href="https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Davuksl/xenia-canary-netplay-steamp2p?style=flat-square&amp;color=abed69&amp;label=Release"></a>
  <img alt="Windows x64" src="https://img.shields.io/badge/Windows-x64-68dfc4?style=flat-square">
  <img alt="Direct3D 12 and Vulkan" src="https://img.shields.io/badge/Direct3D%2012-Vulkan-68dfc4?style=flat-square">
</p>

<p align="center">
  <strong><a href="https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/download/v1.0.0/Xenia-Canary-Netplay-v1.0.0-Windows-x64.zip">Download for Windows x64</a></strong> /
  <a href="docs/netplay-en.md">Multiplayer guide</a> /
  <a href="https://xenia-webservices-6cww.onrender.com/">Public lobbies</a> /
  <a href="https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/latest">Release notes</a>
</p>

# Xenia Canary Netplay

Play supported Xbox 360 games with friends on Windows. This fork uses [Xenia Web Services](https://github.com/Davuksl/Xenia-WebServices) to find lobbies and Steam P2P to exchange game traffic. Steam runs in a separate helper process so Xenia can handle controller input directly.

## Play with a friend

1. **Install on both PCs.** [Download the Windows ZIP](https://github.com/Davuksl/xenia-canary-netplay-steamp2p/releases/download/v1.0.0/Xenia-Canary-Netplay-v1.0.0-Windows-x64.zip) and extract the entire folder. Keep `steam_net` next to `xenia_canary_netplay.exe`.
2. **Sign in.** Use separate Steam accounts and separate Xbox Live-enabled Xenia profiles. Start Steam before launching Xenia. Both players need the same game and title update.
3. **Choose a server.** In **Netplay > Settings**, select **Xbox Live** and the same API address on both PCs. The public server is `https://xenia-webservices-6cww.onrender.com/`.
4. **Open the game.** Check **Netplay > Status** for API connectivity and **Steam: Connected**. The host creates a searchable lobby with an open slot. The guest selects the same mode and joins from the in-game session list.

[Multiplayer setup and troubleshooting](docs/netplay-en.md) / [Report a network issue](https://github.com/Davuksl/xenia-canary-netplay-steamp2p/issues/new?template=netplay.yml)

<p align="center">
  <img src="assets/minecraft-steam-netplay.png" width="100%" alt="Me and my friends play together">
  <br>
  <em>Minecraft: Xbox 360 Edition / Me and my friends play together over Steam P2P</em>
</p>

## Graphics

New installations use Direct3D 12 with synchronous shader compilation, AMD FidelityFX Super Resolution 1.0 and dithering. Launch with `--gpu=vulkan` to try Vulkan.

Existing configurations take priority. To use the default renderer, update these entries in the existing `[GPU]` section of `xenia-canary-netplay.config.toml`.

```toml
[GPU]
gpu = "d3d12"
async_shader_compilation = false
```

## Project resources

| Resource | Purpose |
| --- | --- |
| [Xenia Web Services](https://github.com/Davuksl/Xenia-WebServices) | Host your own matchmaking server. |
| [Build instructions](docs/building.md) | Compile Xenia from source. |
| [Contributing](.github/CONTRIBUTING.md) / [Code style](docs/style_guide.md) | Prepare a contribution. |

Based on [Xenia Canary](https://github.com/xenia-canary/xenia-canary) and [AdrianCassar's Netplay fork](https://github.com/AdrianCassar/xenia-canary). [License](LICENSE)
