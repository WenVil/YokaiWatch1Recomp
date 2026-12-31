[English](README.md) | **简体中文**

# YokaiWatch1Recomp

《妖怪手表 1 / Yo-kai Watch 1》（Nintendo Switch 版）Windows PC 原生静态重编译运行器，基于 [**peiikai/LASRecomp**](https://github.com/peiikai/LASRecomp) 构建。

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

---

## 版权与合规声明

> [!IMPORTANT]
> - **零内置版权资产**：本仓库及所有发行压缩包**不包含**任何《妖怪手表 1》游戏镜像、NSO 二进制文件、RomFS（`.fa` 等资源包）、游戏字体、主机固件、存档或解密密钥（`prod.keys`）。
> - **非模拟器**：本项目通过离线本机工具链（`yw1gen` + `zig`），将您自己合法提取的 Switch 游戏可执行模块（`exefs/main` 与 `exefs/sdk`）静态重编译为原生 x86-64 动态库（`yw1game_<build16>.dll`），配合 OpenGL 4.5 渲染后端与 HLE 系统服务在 Windows PC 上原生运行。
> - **纯 LGPL / MIT 运行库**：发行包内 FFmpeg 采用纯 LGPLv2.1+ 编译配置（`--disable-gpl`，零 `x264` / `x265` 等 GPL 编解码器），搭配 zlib 授权的 SDL3 与 MIT/BSD 运行时组件。
> - 本项目**不提供**任何获取盗版 ROM 或密钥（`prod.keys`）的途径、链接或工具。

---

## 支持的游戏版本

| 游戏版本与地区 | Title ID | Main Build ID（前 16 位） | 支持状态 | 内置文本 / Mod 支持 |
|---|---|---|---|---|
| **妖怪手表 1（Nintendo Switch 日版 v1.3.0）** | `0100C0000CEEA000` | `B6E172353E696E65` | **✅ 已实测验证（完整 60 FPS）** | 遵循游戏原始数据语言（默认 `game_lang = auto`）+ `mods/` LayeredFS 覆盖层 |
| **妖怪手表 1（Nintendo Switch 日版 v1.4.0）** | `0100C0000CEEA000` | `7F35BDFC5DE46CF1` | **✅ 已实测验证（完整 60 FPS）** | 遵循游戏原始数据语言（默认 `game_lang = auto`）+ `mods/` LayeredFS 覆盖层 |
| **其他版本（`v1.0.0` 等）** | `0100C0000CEEA000` | 运行时特征自动定位 | **✅ 全版本通配地址解析** | 基于特征扫描自动定位符号偏移，适配跨版本构建（保持原版 30 FPS） |

---

## 主要特性

- **OpenGL 4.5 硬件渲染、AMD 3D 景深模糊修复、透镜修复、独显首选与高分辨率超采样**：使用虚拟 `1920x1080` 帧缓冲并支持内部分辨率超采样（`res_scale`：`1x` 1080p / `1.5x` 1620p / `2x` 4K 2160p），导出 `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` 自动优先调度独立显卡；**新增通用 OpenGL 深度/FBO 规范加固，彻底修复 AMD 显卡（RX 580 / RX 6600 XT 等）上 3D 场景全局景深/高斯模糊而 2D UI 锐利的问题**（`DEPTH_COMPONENT*` 采样状态规范化、离屏浮点 RT 诞生清零杜绝未清屏 `RG16F` 在 `GL_BLEND` 下的 `0 * NaN = NaN` 污染、深度 `glMemoryBarrier` 屏障以及无模板附件 FBO 的 `GL_STENCIL_TEST` 保护）；采用全版本通用的纯 OpenGL 状态机修复妖怪手表搜索透镜缺陷（自动追踪打包 `D24S8` 离屏模板漏清并抑制模板写入阶段的 AlphaTest，彻底消除奇偶帧闪烁与 ~38° 斜向矩形挖空，兼容所有游戏版本）；支持窗口 / 无边框全屏 / 独占全屏（`window_mode`）、`16:9` 等比或铺满拉伸（`aspect_mode`）及宿主独占控制的多档垂直同步（`mailbox` / `fifo` / `immediate` —— 阻止游戏侧 `eglSwapInterval(1)` 劫持，并结合 Windows 高精度等待计时器解决高刷屏/独显下的 50–59 FPS 掉拍问题，实测稳锁 `60.00 FPS`）。
- **真 60 帧玩法节奏全修正与实时倍速（`1.0x` ~ `3.0x`）**：同时为 Switch 日版 **`v1.3.0` (`B6E172353E696E65`) 与 `v1.4.0` (`7F35BDFC5DE46CF1`)** 原生解锁 **60 FPS**（默认开启，可在启动器或 `F1` 显示设置中随时热切换回原版 `30 FPS`，`fps_mode`；未验证版本自动安全维持 `30 FPS`）。包含跟随相机平滑插值、妖怪手表透镜准星/相机转速归一化，以及 **`op_0848` 30 FPS 栅栏放行修复**（根治 60 FPS 下战斗必杀技/净化小游戏结束后卡在 `BattleMenuErMain` `op_0848() < 2.0f` 导致的大招延迟、无法触发与无法按 B 取消问题，并移除 `beta4` 中会吞键的 `CMNDEVENT` 跳帧钩子，全程原生 60 FPS 流畅运行、不降帧）。支持按 **`F3`** 或设置随时切换 `1.0x` / `1.5x` / `2.0x` / `3.0x` 倍速（`game_speed`），可与 60 帧直接叠加并保持过场影片自动回归 `1.0x`。
- **LayeredFS Mod 覆盖层（`mods/`，原生兼容多语言翻译补丁）**：基于通用 Switch RomFS LayeredFS 挂载机制，无需为单一语种单独适配，放入 `mods/<Mod名称>/romfs/` 即可即插即用（社区已实测**英文补丁**与**西班牙语补丁**均正常运行，同样支持法语、意大利语、民间中文补丁及改模包），增删或切换 Mod 无需重新编译游戏代码。
- **五国语言高 DPI 启动器与 `F1` 实时覆盖菜单**：启动前端与游戏内设置菜单（`F1` 或手柄 `Minus + Plus`）均完整支持 **简体中文 / 繁體中文 / English / 日本語 / 한국어** 高 DPI 无缺字渲染（加载 Windows ClearType/DirectWrite 系统字体与开源 OFL 字体）。
- **手柄 / 键鼠 / 触摸全面适配**：提供 Nintendo Switch 物理键位与 Xbox 字母键位预设（注意：`Xbox` 仅重映射手柄输入布局，不会替换游戏内显示的 Switch 按键图标），支持全按键自定义、手柄震动强度调节（`rumble_strength`）以及鼠标点击直接映射触屏交互；设置保存在 `yokaiwatch1.ini`。
- **极速双模块自构建与存档备份**：首次运行通过自带的 `yw1gen.exe` 与精简版 `Zig 0.17.0` 编译器并发重编译 `main` + `sdk` 为 `yw1game_<build16>.dll`（中间产物缓存于 `.gamebuild/`），存档保存于 `save/` 并自动备份到 `save_backups/`。

---

## 系统要求

- **操作系统**：Windows 10 / 11（64-bit）
- **处理器**：支持 **AVX2** 与 **FMA** 指令集的 x86-64 CPU（`x86-64-v3`）
- **显卡**：支持 **OpenGL 4.5** 并已安装最新显卡驱动的独立显卡或核显
- **内存 / 磁盘**：建议 8 GB 及以上内存；预留约 1 GB 可用空间用于代码生成缓存与模块构建

---

## 快速上手

### 第 1 步：下载并完整解压发行包

从 [WenVil/YokaiWatch1Recomp Releases](https://github.com/WenVil/YokaiWatch1Recomp/releases) 页面（`https://github.com/WenVil/YokaiWatch1Recomp`）下载最新发行包 **`YokaiWatch1Recomp-v1.0.0-beta6-windows.zip`**。

> [!WARNING]
> **务必先将整个 `.zip` 压缩包完整解压到可写的本地目录**（如 `D:\Games\YokaiWatch1Recomp\`），再进入解压目录双击 **`YokaiWatch1Recomp.exe`**。  
> **切勿直接在 Windows 压缩包预览界面中双击 `.exe`**——程序需要读取同目录下的 DLL、`zig/`、`helper/yw1gen/`、`gamelib-src/` 与字体资源。

> [!TIP]
> **从 `v1.0.0-beta5` 覆盖升级**：`v1.0.0-beta6` 为纯运行时 OpenGL 修复，`GAMELIB_ID`（`d8e86183dd367a36`）保持完全一致，覆盖后直接复用既有 `yw1game_<build16>.dll`，**无需重编**！  
> **从 `v1.0.0-beta1` ~ `beta4` 覆盖升级**：因 `beta5+` 更新了 60 FPS 钩子集，首次启动将自动重编一次游戏 DLL（约 3–4 分钟）。无论从哪一版升级，原 `save/` 存档、`yokaiwatch1.ini` 配置与 `mods/` 均完全保留。

### 第 2 步：准备合法提取的 `exefs` 与 `romfs` 文件夹

从您自己合法持有的 Switch 版《妖怪手表 1》（`0100C0000CEEA000`）中导出游戏数据（例如在 Switch 端使用开源工具 `nxdumptool`，或在 PC 上使用 `hactoolnet` / `nstool` 配合您自己主机的 `prod.keys` 解包）：

```text
YokaiWatch1_GameFiles/
├── exefs/
│   ├── main
│   ├── main.npdm
│   ├── rtld
│   └── sdk
└── romfs/
    └── yw1_a.fa   （以及同目录下的其他 romfs 资源）
```

*（可选）启用 Mod / 翻译补丁*：在程序目录（或自定义数据目录）下的 `mods/<Mod名称>/romfs/` 放入与原版路径一致的覆盖文件即可自动生效。

### 第 3 步：构建并运行

运行 **`YokaiWatch1Recomp.exe`**，选择 `YokaiWatch1_GameFiles/` 目录后点击 **「本地构建游戏模块」** 或 **「开始游戏」**。  
首次双模块编译完成后，后续启动将直接复用缓存 `yw1game_<build16>.dll` 秒进。

### 默认快捷键

| 快捷键 | 功能说明 | INI 配置项 |
|---|---|---|
| `F1`（或手柄 `Minus + Plus`） | 打开 / 关闭游戏内设置菜单 | `hotkey_menu` |
| `F2` | 切换性能监视浮层（关 / FPS / 详细） | `hotkey_hud` |
| `F3` | 循环切换游戏倍速（`1.0x` / `1.5x` / `2.0x` / `3.0x`） | `hotkey_speed` |
| `F11` | 切换窗口 / 全屏模式 | `hotkey_fullscreen` |

---

## Mod 与 LayeredFS 覆盖层使用说明

### 社区汉化与多语言补丁使用教程

> [!NOTE]
> **第三方社区作品声明**：以下提及的翻译补丁均为第三方玩家社区独立制作与分发；`YokaiWatch1Recomp` 项目仓库与发行包均**不内置、不打包、不分发**任何第三方 Mod 或游戏版权资产。

`mods/` 采用通用 Switch RomFS LayeredFS 覆盖机制，**原生兼容所有语言的 RomFS 翻译补丁，无需为单一语言单独适配**：
- **已获社区实测**：**英文补丁**与**西班牙语补丁**均已确认可正常运行；同一机制也直接兼容**法语 / 意大利语 / 民间中文**等各类 Switch RomFS 翻译补丁及贴图/模型/玩法 Mod（`mods/` 下存在多个 Mod 文件夹时按目录名字母序依次叠加）。
- **已验证英文补丁原帖**：[*YO-KAI WATCH 1 for Switch English Translation*（GameBanana）](https://gamebanana.com/mods/516048)（`https://gamebanana.com/mods/516048`），已在 `v1.3.0` 配合 **Release 1.2.0** 实测通过。

#### 三步安装方法

1. 从社区页面（如上述 GameBanana 链接）下载对应语言的 Switch RomFS 补丁压缩包并解压。
2. 在启动器中点击 **Open Mods Folder / 打开 Mods 目录**（或 RecompLauncher 的 `mods` 文件夹入口），打开 `<data_root>/mods/` 目录。
3. 将包含 `romfs/` 的文件夹放入 `<data_root>/mods/<mod_name>/romfs/...`（例如自定义目录名 `en_patch`，或直接放入解压出的 `0100C0000CEEA000`），确认启动器中的 **Enable mods/** 已开启（显示如 `Mods: 1 active` / `Mods: 1 个已启用`）即可直接启动（**增删或更换 Mod 无需重新编译**）。

#### 正确 vs 错误目录结构示例

```text
# 正确（可正常加载）：
mods/en_patch/romfs/...
mods/0100C0000CEEA000/romfs/...

# 错误（无法识别）：
mods/romfs/...
mods/en_patch/0100C0000CEEA000/romfs/...
```

---

## 命令行参数与启动器集成（`RecompLauncher`）

项目包含通过校验的 [recomplauncher.json](recomplauncher.json) 配置清单，支持以下命令行与环境变量：

| 参数 / 环境变量 | 说明 |
|---|---|
| `--game-dir <path>` | 指定包含 `exefs/` 与 `romfs/` 的已解包游戏根目录。 |
| `--build-only` | 无界面仅编译 `yw1game_<build16>.dll` 并退出；在 `stdout` 输出 `progress <0.000~1.000> <stage>` 进度行。 |
| `--play` | 跳过启动器界面，直接使用指定或已配置的目录进入游戏。 |
| `RECOMPLAUNCHER_MODE` | 指定启动模式（`build` / `play` / `launcher`）。 |
| `RECOMPLAUNCHER_DATA` / `LARECOMP_DATA_ROOT` | 指定用户数据目录（包含 `yokaiwatch1.ini`、`save/`、`mods/`、`.gamebuild/`）。 |
| `RECOMPLAUNCHER_PAD` | 覆盖初始手柄映射预设（`nintendo` / `xbox` / `playstation`）。 |
| `YW1_EXP_60FPS` | 强制锁定帧率模式（`1` = 日版 `v1.3.0` / `v1.4.0` 原生 60 FPS，`0` = 原版 30 FPS）；优先级高于 `yokaiwatch1.ini` 中的 `fps_mode`。 |

---

## 从源码构建（Windows MSYS2 UCRT64）

从源码编译及生成纯 LGPL 分发包（`make dist`）的详细步骤请参阅 [docs/BUILD-windows.md](docs/BUILD-windows.md)。

---

## 致谢与开发声明

- **上游致谢**：核心静态重编译引擎、AArch64 指令提升/转译器、HLE 系统服务与自构建缓存框架源自 [**peiikai/LASRecomp**](https://github.com/peiikai/LASRecomp)（MIT License）。  
  **请勿向 `peiikai/LASRecomp` 提交任何《妖怪手表 1》相关的 Issue 或 Pull Request！** 所有适配、渲染、构建或运行问题请仅在本仓库反馈。
- **开发方式透明声明**：《妖怪手表 1》逆向适配、OpenGL 4.5 兼容层实现、ASTC 软解解码、动态步长/倍速机制、LayeredFS Mod 挂载、纯 LGPL 依赖瘦身与自动化回归测试均由**人类主导架构决策、测试设计与验收，并结合 AI 辅助编码开发完成**。
- **开源许可**：详见 [LICENSE](LICENSE) 与 [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)。
