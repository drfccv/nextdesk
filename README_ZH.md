<p align="center">
  <img src="docs/images/crossdesk-banner.svg" alt="NextDesk" width="360">
</p>

# NextDesk

NextDesk 是一个开源远程桌面客户端。你可以从另一台电脑或手机操作远端电脑、在会话中传输文件，也可以在桌面墙上集中查看和管理多台设备。跨网络可通过设备 ID 连接。同一局域网或 VPN 内也可通过 IP 直连，无需信令服务器。

[English](README.md) · [下载](#download) · [快速连接](#quick-start) · [从源码构建](#build) · [自托管](#self-hosting)

<a id="download"></a>

## 下载与平台支持

NextDesk 源码已公开。正式安装包发布后可在 [GitHub Releases](https://github.com/drfccv/nextdesk/releases) 下载。目前可按[构建步骤](#build)自行编译体验。

| 平台 | 支持角色 | 文档 |
| --- | --- | --- |
| Windows、macOS、Linux | 主控与被控 | [桌面构建](docs/BUILD.md) |
| Android、iOS / iPadOS | 主控 | [Android](apps/android/README.md) · [iOS / iPadOS](apps/ios/README.md) |
| 鸿蒙 | PC 和移动端开发版 | [鸿蒙 PC](apps/harmony/desktop-port/README.md) · [手机和平板](apps/harmony/README.md) |
| CLI、MCP | 终端控制与自动化 | [CLI](apps/cli/README.md) · [MCP](apps/mcp/README.md) |

<a id="features"></a>

## 主要功能

- **操作远端电脑。** 使用键鼠、切换远端显示器、同步文本剪贴板，以及双向传输文件和文件夹。
- **在桌面墙管理多台电脑。** 按组查看实时预览，从网格进入远控会话，或向多台电脑批量发送文件。 [桌面墙指南](docs/deskhub.md)
- **限制可连接的设备。** 桌面被控端可要求控制端通过可信设备配对，再验证连接密码。 [可信设备与配对](docs/CONNECTIONS.md#trusted-devices)
- **访问无人值守电脑。** Windows 服务支持锁屏与登录界面控制，Linux 可配置无头桌面。 [Windows 服务](#windows-service) · [Linux 无头运行](docs/HEADLESS.md)

<a id="quick-start"></a>

## 快速连接

**设备 ID。** 在被控电脑上打开 NextDesk，等待它连接到信令服务器。在控制端输入被控电脑显示的设备 ID 和连接密码。自托管时，两端需配置同一台信令服务器。

<a id="lan-direct"></a>

**IP 直连。** 在被控电脑的 **设置 → 常规 → 网络连接** 中启用 IP 直连。在控制端输入被控电脑显示的 IP 地址、端口和独立的直连密码。两端需在同一局域网或通过 VPN 互相可达。 [连接指南](docs/USER_GUIDE.md#quick-start)

<a id="preview"></a>

[桌面墙与会话配图](docs/images/README.md)

<a id="build"></a>

## 从源码构建

```sh
git clone --recurse-submodules https://github.com/drfccv/nextdesk.git
cd nextdesk
```

安装 Xmake 3.1.1 或更新版本，以及对应平台的工具链。Windows x64 使用 Visual Studio 2022 及其 C++ 和 Clang 组件。在仓库根目录用 PowerShell 7 执行以下命令。

```powershell
pwsh -File apps/desktop/scripts/windows/prepare_vdd.ps1
xmake f -p windows -a x64 -m release --USE_CUDA=false -y
xmake b crossdesk
xmake r crossdesk
```

`crossdesk` 是 NextDesk 桌面应用在 Xmake 中的构建目标。各平台的依赖、打包和签名步骤见对应文档。 [Windows、macOS 与 Linux](docs/BUILD.md) · [Android](apps/android/README.md) · [iOS](apps/ios/README.md) · [鸿蒙](apps/harmony/README.md)

<a id="windows-service"></a>

### Windows 锁屏与登录前访问

在被控电脑上安装 NextDesk Service 后，可以控制 Windows 锁屏和登录界面。服务状态、启停命令和登录前访问的配置方法见 [Windows 服务指南](docs/USER_GUIDE.md#windows-service)。

<a id="self-hosting"></a>

## 自托管

可以自行部署上游 CrossDesk 信令服务端和 TURN 中继，再为两端配置同一信令服务地址。只在局域网或 VPN 内使用时也可直接用 IP 连接。 [自托管指南](docs/SELF_HOSTING.md)

## 贡献与反馈

提交问题时请附上两端的系统和客户端版本、连接方式及复现步骤。桌面端可以在反馈菜单中导出诊断日志。 [GitHub Issues](https://github.com/drfccv/nextdesk/issues) · [常见问题](docs/FAQ.md) · [文档索引](docs/README.md)

## 许可证与上游署名

NextDesk 基于 JUNKUN DI 及贡献者开发的 CrossDesk，采用 GPL-3.0-only。修改后的 MiniRTC 子模块保留 LGPL-3.0-only，其第三方组件继续遵循各自的许可证。 [CrossDesk 上游](https://github.com/kunkundi/crossdesk) · [修改与许可声明](NEXTDESK-NOTICE.txt) · [GPLv3](LICENSE) · [二进制分发与对应源码](docs/DISTRIBUTING.md) · [隐私说明](PRIVACY.md)
