<p align="center">
  <img src="assets/netplay.svg" width="100%" alt="Xenia Canary Netplay · Xbox 360 · Steam P2P">
</p>

<p align="center">
  <a href="https://github.com/Davuksl/xenia-canary/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Davuksl/xenia-canary?style=flat-square&amp;color=abed69&amp;label=Release"></a>
  <img alt="Windows x64" src="https://img.shields.io/badge/Windows-x64-68dfc4?style=flat-square">
  <img alt="Direct3D 12 and Vulkan" src="https://img.shields.io/badge/Direct3D%2012-Vulkan-68dfc4?style=flat-square">
</p>

<p align="center">
  <strong><a href="https://github.com/Davuksl/xenia-canary/releases/download/v2026.12.18-lobby-fix/Xenia-Canary-Netplay-Windows-x64-Lobby-Fix.zip">Скачать для Windows x64</a></strong> ·
  <a href="https://github.com/Davuksl/xenia-canary/releases/latest">Что нового</a> ·
  <a href="https://xenia-webservices-6cww.onrender.com/">Лобби онлайн</a> ·
  <a href="docs/netplay-en.md">English guide</a>
</p>

# Как играть с другом через Steam

**Xenia Canary Netplay** — версия эмулятора Xbox 360 для сетевой игры через Steam. Для игры вдвоём нужны два компьютера, два аккаунта Steam и совместимые копии игры.

> [!IMPORTANT]
> Если вы скачивали первую сборку DX12, обновите оба компьютера до **Steam Lobby Fix**. Старая версия могла отправить серверу сообщение о выходе, пока хост оставался в игре.

Xenia Web Services помогает найти лобби. Xenia использует Steam P2P для игровых пакетов, когда доступен Steam и сервер вернул идентификаторы участников. Если маршрут Steam недоступен, возможен переход на обычный UDP.

## 01 · Подготовка на обоих компьютерах

1. Скачайте одинаковый ZIP из **Assets** и распакуйте целиком в папку с правом записи. Рядом с `xenia_canary_netplay.exe` оставьте папку `steam_net` с файлами `xenia-steam-net-broker.exe` и `steam_api64.dll`.
2. Войдите в разные аккаунты Steam. Оставьте Steam открытым и запустите `xenia_canary_netplay.exe` напрямую. Сетевой помощник запускается автоматически с App ID 480.
3. Каждый игрок использует свой профиль Xenia с доступом к Xbox Live. Запустите одинаковую версию игры с одинаковым обновлением.
4. В **Netplay → Settings** выберите **Xbox Live** и один и тот же адрес API. Для публичного сервера используйте `https://xenia-webservices-6cww.onrender.com/`.
5. После запуска игры откройте **Netplay → Status**. Проверьте подключение к API и строку **Steam: Connected**. До обмена пакетами счётчик может показывать 0 peers.

## 02 · Создание и поиск лобби

**Хост** открывает сетевой режим игры, создаёт доступное для поиска лобби со свободным местом и остаётся в нём. Для первого теста отключите режим «только для друзей».

**Друг** открывает тот же режим, обновляет список сетевых игр и выбирает лобби хоста. Например, в Minecraft для мини-игр оба игрока должны выбрать одну и ту же мини-игру. Названия пунктов и поддержка поиска зависят от игры. Приглашение через оверлей Steam не требуется.

## 03 · Если не получается

- **Steam: Unavailable** — закройте Xenia, проверьте вход в Steam и файлы в `steam_net`, затем запустите Xenia снова.
- **Лобби пропадает через несколько минут** — обновите Xenia у обоих игроков, особенно у хоста. Перезапустите эмулятор и создайте лобби заново.
- **Лобби не видно** — сверьте сервер, режим, обновление игры и доступность мест. Для публичного сервера проверьте список открытых лобби на [странице сервера](https://xenia-webservices-6cww.onrender.com/).
- **Лобби видно, но подключение зависает** — проверьте статус Steam у обоих игроков. Подключение к API само по себе не подтверждает обмен игровыми пакетами. На собственном сервере нужна версия с поддержкой `steamId`.

## Настройки и разработка

| Раздел | Где найти |
| --- | --- |
| Графика | В новой установке включены Direct3D 12, FSR 1.0 и дизеринг. Для Vulkan запустите Xenia с `--gpu=vulkan`. |
| Существующий конфиг | В разделе `[GPU]` файла `xenia-canary-netplay.config.toml` задайте `gpu = "d3d12"` и `async_shader_compilation = false`. |
| Сетевые ошибки | [Создать отчёт](https://github.com/Davuksl/xenia-canary/issues/new?template=netplay.yml). Уберите из логов IP, Steam ID, XUID и личные пути. |
| Свой сервер | [Xenia Web Services](https://github.com/Davuksl/Xenia-WebServices) |
| Исходный код | [Сборка](docs/building.md) · [Стиль кода](docs/style_guide.md) · [Участие](.github/CONTRIBUTING.md) |

На основе [Xenia Canary](https://github.com/xenia-canary/xenia-canary) и [Xenia Canary Netplay от AdrianCassar](https://github.com/AdrianCassar/xenia-canary). [Лицензия](LICENSE).
