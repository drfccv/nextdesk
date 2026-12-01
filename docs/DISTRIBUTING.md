# NextDesk 二进制分发 / Binary distribution

NextDesk 基于 CrossDesk 修改构建。每次分发时，将 [NextDesk 修改与许可声明](../NEXTDESK-NOTICE.txt)、[GNU GPL 第 3 版](../LICENSE)、[MiniRTC 的 GNU LGPL 第 3 版](../deps/submodules/minirtc/LICENSE) 及适用的组件声明随包交付。更新修改声明的日期和内容，使其与发布版本相符。

发布二进制时，按 GPLv3 第 6 节向接收者提供与二进制**完全对应**的源码。对于在线发布，可将对应源码归档与二进制并列提供。源码应覆盖实际使用的 NextDesk 和 MiniRTC 修改、所需的依赖源码、补丁，以及用于生成、安装、修改和重新链接该版本的脚本与配置。以「关于 NextDesk → 开源组件」的构建目录核对依赖版本和许可。对采用 LGPLv3 的 MiniRTC，随附其许可及声明，并按 LGPLv3 第 4 节提供适用的替换或重新链接方式。发布说明记录二进制对应的提交或源码归档地址。

NextDesk is a modified build of CrossDesk. Distribute the modification notice, GPLv3 and LGPLv3 license texts, and applicable third-party notices with the binaries. Keep the date and description of modifications current for the release.

Provide the exact Corresponding Source to recipients under GPLv3 section 6. For online releases, a source archive can be offered alongside the binaries. Include the NextDesk and MiniRTC changes, required dependency sources and patches, and the scripts and settings needed to build, install, modify and relink that version. Use the component catalog in About NextDesk to verify versions and licenses. For the LGPLv3 MiniRTC library, include its license and notices and provide an applicable replacement or relinking route under LGPLv3 section 4. Record the source archive or exact revision in the release notes.

构建鸿蒙移动版发布包时，将 `NEXTDESK_CORRESPONDING_SOURCE_URL` 设为该安装包对应源码的公开 HTTPS 下载地址。该地址会显示在「关于 NextDesk → 源码与构建说明」。`NEXTDESK_SOURCE_URL` 可用于标注基础仓库。

For a HarmonyOS mobile release, set `NEXTDESK_CORRESPONDING_SOURCE_URL` to the public HTTPS download for the exact package's Corresponding Source. About NextDesk displays that URL under Source and build instructions. Use `NEXTDESK_SOURCE_URL` to identify the base repository.

## 取得对应源码 / Get the corresponding source

NextDesk pins its modified MiniRTC source on the `minirtc` branch of this repository. Use `git clone --recurse-submodules` and check out the release commit, then run `git submodule update --init --recursive`. The source archive on the release page includes both source trees. Use a Git checkout for platform builds that generate revision or tag metadata.

To create the archive from a tagged checkout, run:

```sh
python scripts/archive_source.py --ref HEAD --output nextdesk-source.tar.gz
```

To rebuild with a modified MiniRTC, edit the initialized submodule and build the client again for your platform as described in [Build from source](BUILD_EN.md). Do not enable official release signing for this build. On Windows, run the VDD preparation script before configuring and building. On mobile, see the platform build instructions for signing your own build. When publishing, keep the required third-party sources available and use the platform source catalogs and build recipes to identify the exact versions and patches.
