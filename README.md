<p align="center">
    <a href="https://github.com/xenia-canary/xenia-canary/tree/canary_experimental/assets/icon">
        <img height="256px" src="https://raw.githubusercontent.com/xenia-canary/xenia/master/assets/icon/256.png" />
    </a>
</p>

<h1 align="center">Xenia Canary Netplay - Xbox 360 Emulator</h1>

[![Release](https://img.shields.io/github/v/release/Davuksl/xenia-canary?label=release)](https://github.com/Davuksl/xenia-canary/releases/latest)
[![CI](https://github.com/Davuksl/xenia-canary/actions/workflows/Orchestrator.yml/badge.svg?branch=netplay_canary_experimental)](https://github.com/Davuksl/xenia-canary/actions?query=branch%3Anetplay_canary_experimental)

A fork of [Xenia Canary](https://github.com/xenia-canary/xenia-canary) that adds online multiplayer to Xbox 360 games, over the internet (emulated Xbox Live) or on a local network (Systemlink).

Sessions are matched through [Xenia Web Services](https://github.com/Davuksl/Xenia-WebServices#xenia-web-services), a REST API that anyone can self-host. Sessions currently online on the public server are listed at **[xenia-webservices-6cww.onrender.com](https://xenia-webservices-6cww.onrender.com)**.

## Как играть с другом через Steam (Windows x64)

[Скачать сборку](https://github.com/Davuksl/xenia-canary/releases/latest) · [Открытые лобби](https://xenia-webservices-6cww.onrender.com/) · [Сервер](https://github.com/Davuksl/Xenia-WebServices)

Xenia Web Services помогает найти лобби. Xenia использует Steam P2P для игровых пакетов, когда доступен Steam и сервер вернул идентификаторы участников. Если маршрут Steam недоступен, возможен переход на обычный UDP.

### На обоих компьютерах

1. Скачайте одинаковый ZIP из **Assets** и распакуйте целиком в папку с правом записи. Рядом с `xenia_canary_netplay.exe` оставьте папку `steam_net` с файлами `xenia-steam-net-broker.exe` и `steam_api64.dll`.
2. Войдите в разные аккаунты Steam. Оставьте Steam открытым и запустите `xenia_canary_netplay.exe` напрямую. Сетевой помощник запускается автоматически с App ID 480.
3. Каждый игрок использует свой профиль Xenia с доступом к Xbox Live. Запустите одинаковую версию игры с одинаковым обновлением.
4. В **Netplay → Settings** выберите **Xbox Live** и один и тот же адрес API. Для публичного сервера используйте `https://xenia-webservices-6cww.onrender.com/`.
5. После запуска игры откройте **Netplay → Status**. Проверьте подключение к API и строку **Steam: Connected**. До обмена пакетами счётчик может показывать 0 peers.

### Создание и поиск лобби

**Хост** открывает сетевой режим игры, создаёт доступное для поиска лобби со свободным местом и остаётся в нём. Для первого теста отключите режим «только для друзей».

**Друг** открывает тот же режим, обновляет список сетевых игр и выбирает лобби хоста. Например, в Minecraft для мини-игр оба игрока должны выбрать одну и ту же мини-игру. Названия пунктов и поддержка поиска зависят от игры. Приглашение через оверлей Steam не требуется.

### Если не получается

- **Steam: Unavailable** — закройте Xenia, проверьте вход в Steam и файлы в `steam_net`, затем запустите Xenia снова.
- **Лобби пропадает через несколько минут** — обновите Xenia у обоих игроков, особенно у хоста. Перезапустите эмулятор и создайте лобби заново.
- **Лобби не видно** — сверьте сервер, режим, обновление игры и доступность мест. Для публичного сервера проверьте список открытых лобби по ссылке выше.
- **Лобби видно, но подключение зависает** — проверьте статус Steam у обоих игроков. Подключение к API само по себе не подтверждает обмен игровыми пакетами. На собственном сервере нужна версия с поддержкой `steamId`.

## Features

* **Xbox Live** - Create, search and join online sessions through a Xenia Web Services server.
* **Systemlink** - LAN play, including over tunnels/VPNs such as XLink Kai.
* **UPnP** - Automatic port forwarding on supported routers.
* **Friends & profiles** - Friends lists, gamerpics and Discord rich presence.
* **XStorage** - Title storage content served from the backend, with a local fallback.
* **Update checker** - Notifies you when a new netplay build is available.
* **Windows & Linux** builds.

## Builds

* [Latest release](https://github.com/Davuksl/xenia-canary/releases/latest)
* [Mousehook](https://github.com/marinesciencedude/xenia-canary-mousehook/releases?q=Netplay) - Netplay with mouse and keyboard support for a limited number of games.
