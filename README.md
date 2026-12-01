<p align="center">
  <img src="docs/images/crossdesk-banner.svg" alt="NextDesk" width="360">
</p>

# NextDesk

NextDesk is an open-source remote desktop client. Control a computer from another desktop or a phone, transfer files during a session, and use DeskHub to view and manage multiple remote screens. Connect by device ID across networks, or connect directly over a LAN or VPN without a signaling server.

[简体中文](README_ZH.md) · [Download](#download) · [Quick start](#quick-start) · [Build from source](#build) · [Self-hosting](#self-hosting)

<a id="download"></a>

## Download and platform support

The NextDesk source is available now. When official installers are published, they will appear on the [GitHub Releases page](https://github.com/drfccv/nextdesk/releases). To try NextDesk today, follow the [build instructions](#build).

| Platform | Role | Guide |
| --- | --- | --- |
| Windows, macOS, Linux | Controller and host | [Desktop build](docs/BUILD_EN.md) |
| Android, iOS / iPadOS | Controller | [Android](apps/android/README.md) · [iOS / iPadOS](apps/ios/README.md) |
| HarmonyOS | Development builds for PC and mobile | [PC](apps/harmony/desktop-port/README.md) · [Phone and tablet](apps/harmony/README.md) |
| CLI, MCP | Controller and automation | [CLI](apps/cli/README.md) · [MCP](apps/mcp/README.md) |

<a id="features"></a>

## What you can do

- **Work on a remote computer.** Send keyboard and mouse input, switch monitors, sync text through the clipboard, and transfer files and folders in either direction.
- **Manage several computers in DeskHub.** Group devices, preview their screens, open a session from the grid, and send files to multiple machines. [DeskHub guide](docs/deskhub.md)
- **Control who can connect.** Require trusted-device pairing in addition to the connection password on a desktop host. [Pairing guide](docs/CONNECTIONS.md#trusted-devices)
- **Access unattended computers.** Use the Windows service for lock-screen and sign-in access, or configure a headless Linux session. [Windows service](#windows-service) · [Headless Linux](docs/HEADLESS_EN.md)

<a id="quick-start"></a>

## Connect to a computer

**Device ID.** Open NextDesk on the computer you want to control. Once it connects to the signaling server, enter the device ID shown on that computer in the controller, then enter its connection password. When self-hosting, configure both clients to use the same signaling server.

<a id="lan-direct"></a>

**Direct IP.** Enable Direct IP on the host in **Settings → General → Network Connection**. On the controller, enter the address and port displayed by the host, followed by its separate Direct IP password. Both devices need to be reachable over the LAN or VPN. [Connection guide](docs/USER_GUIDE_EN.md#quick-start)

<a id="preview"></a>

[DeskHub and session screenshots](docs/images/README.md)

<a id="build"></a>

## Build from source

```sh
git clone --recurse-submodules https://github.com/drfccv/nextdesk.git
cd nextdesk
```

Install Xmake 3.1.1 or later and the toolchain for your platform. On Windows x64, use Visual Studio 2022 with the C++ and Clang components. Run the following in PowerShell 7 from the repository root.

```powershell
pwsh -File apps/desktop/scripts/windows/prepare_vdd.ps1
xmake f -p windows -a x64 -m release --USE_CUDA=false -y
xmake b crossdesk
xmake r crossdesk
```

`crossdesk` is the Xmake target for the NextDesk desktop application. Follow the platform guides for dependencies, packaging, and signing. [Windows, macOS, and Linux](docs/BUILD_EN.md) · [Android](apps/android/README.md) · [iOS](apps/ios/README.md) · [HarmonyOS](apps/harmony/README.md)

<a id="windows-service"></a>

### Windows lock screen and sign-in

Use NextDesk Service on the host to control the lock screen and sign-in screen. The Windows guide covers service status, start and stop commands, and setup for access before anyone signs in. [Windows service guide](docs/USER_GUIDE_EN.md#windows-service)

<a id="self-hosting"></a>

## Self-hosting

Deploy the upstream CrossDesk signaling server and a TURN relay, then set the server address on both devices. Direct IP is also available for computers that can reach each other over a LAN or VPN. [Self-hosting guide](docs/SELF_HOSTING_EN.md)

## Contributing and support

Include the client versions, operating systems on both ends, connection method, and steps to reproduce when reporting a problem. The desktop app can export diagnostics from its feedback menu. [GitHub Issues](https://github.com/drfccv/nextdesk/issues) · [Troubleshooting](docs/FAQ.md) · [Documentation index](docs/README.md)

## License and credits

NextDesk is a fork of CrossDesk, originally developed by JUNKUN DI and contributors. NextDesk is licensed under GPL-3.0-only. The modified MiniRTC submodule retains LGPL-3.0-only for its original code and NextDesk's changes to that code. Third-party components retain their own licenses. [CrossDesk upstream](https://github.com/kunkundi/crossdesk) · [Modification notice](NEXTDESK-NOTICE.txt) · [GPLv3](LICENSE) · [Binary distribution and corresponding source](docs/DISTRIBUTING.md) · [Privacy](PRIVACY.md)
