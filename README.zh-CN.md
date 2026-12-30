# PinPix

> **Windows x64 预发布版 4** · [下载、使用和构建说明](WINDOWS.md)。此标签保留 Windows 移植版源码，下方功能与打包指南适用于 [Linux 正式版](https://github.com/EPower233/PinPix/tree/main)。

[English](README.md) | 简体中文 · [中文源码导读](docs/SOURCE_GUIDE.zh-CN.md) · [Source guide](docs/SOURCE_GUIDE.md)

PinPix 是一款使用 **Qt 6 / C++20** 编写的 Linux 原生截图、标注、桌面贴图、离线 AI 识别与录屏工具，采用 **Wayland 优先**架构（深度适配 KDE Plasma 6 / KWin、Hyprland / Sway / Niri、GNOME / COSMIC），同时提供完整的 X11 桌面支持。

PinPix 为独立实现的 MIT 开源项目，参考 PixPin 的交互习惯进行设计，不包含任何第三方闭源源码或私有模型，不依赖云端账号。

## 核心特性

- **全桌面原生捕获**
  - **KDE Plasma 6 (Wayland)**：KWin `ScreenShot2` 零弹窗冻结截屏、`KWinBridge` 窗口树与 `wlr-layer-shell` 覆盖层。
  - **Hyprland / Sway / Niri (wlroots / Smithay)**：`grim` + 合成器 IPC 窗口树 + `wlr-layer-shell`。
  - **GNOME / COSMIC**：`xdg-desktop-portal` 截图、录屏与全局快捷键（支持无 KF6、无 X11 的纯 Wayland 构建）。
  - **X11（XFCE / Cinnamon / MATE / i3 / Openbox / LXQt）**：XCB + MIT-SHM（支持 16/24/32 位色深与 HiDPI）、RandR 多屏、XFixes 光标合成、EWMH 窗口过滤、XShape 鼠标穿透与平铺 WM 自动浮动提示、`XGrabKey` 全局热键与 `xclip` 持久剪贴板（图片/GIF/文件列表/文本；`xsel` 仅支持纯文本持久剪贴板）。
  - 智能窗口/控件吸附（`Tab` / 滚轮切层级）、单屏/跨屏切换（`M`）、放大镜取色（`Alt` + `WASD` + `C`）、延时/预设/套索/多边形/多选区截图、对齐辅助线与圆角阴影边框。
- **就地标注与非破坏式图层编辑器**
  - 矩形、椭圆、箭头、折线、画笔、荧光笔、文字（支持 Fcitx5/IBus 预编辑）、自动重排编号、马赛克、高斯模糊、聚光灯、放大镜、水印与橡皮擦。
  - 图层管理面板、`.pinpix` 工程文件保存与二次编辑、打印与 PDF 导出。
- **桌面贴图**
  - 支持图片、动图（GIF/WebP/APNG）、纯文本/富文本、色值卡片、文件列表、LaTeX 数学公式卡片与实时窗口贴图。
  - 固定表面局部损伤重绘、鼠标穿透与可拖动退出手柄（`P`）、贴图内直接划词 OCR/翻译（`T`）、缩略图裁剪、非破坏性滤镜、分组管理与跨会话恢复。
- **可选离线 ONNX AI 视觉套件（零编译期依赖）**
  - 运行时通过 `QLibrary` 按需加载系统 `libonnxruntime.so`，一键下载经 SHA-256 校验的开源权重；未安装时自动回退至经典离线引擎：
    - **PP-OCRv4 Mobile**（中英 OCR、贴图选字、自动隐私脱敏）→ 回退 Tesseract
    - **Pix2Text-MFR INT8**（公式转 LaTeX / MathML / OMML）→ 回退 CLI / 启发式
    - **ISNet-INT8 / U2-Netp**（神经抠图去背景与笔刷微调）→ 回退边缘泛洪
    - **Big-LaMa INT8**（物体擦除与去水印）→ 回退泊松修补
  - 表格识别导出 CSV / `.xlsx`、文档版面还原 Markdown / `.docx`、ZXing 1D/2D 条码识别、文本与原位图片翻译。
- **长截图、拼图、录屏与脚本自动化**
  - 纵向/横向长截图（SSE2 加速重叠对齐、固定栏裁剪、支持超 32k 像素）与自由多图拼图工作台。
  - 框选后按 `Ctrl+L` 开始长截图，可以向上或向下滚动。拖动状态文字可移动浮条，点击缩略图可收起预览，点“预览”可重新打开。先点击浮条，再在 5 秒内按两次 `R`，即可放弃已有进度，从当前位置重新截取。
  - 浮条亮红灯时，当前画面还没接上。请滚回预览显示的位置，再慢慢滚动。此时点“完成”可以选择继续截图或仅保留已接上的部分。常驻模式下也可再次按截图快捷键结束。命令行遇到部分成图会输出 `SCROLL partial`，退出码为 `5`。单次截图无法显示浮条时，请缩小选区或用 `--scroll-ms` 指定时长。
  - 流水线区域录屏（PipeWire / ScreenShot2 / X11 MIT-SHM），支持 MP4 / GIF / 动态 WebP、双轨混音、键鼠 HUD、V4L2 摄像头画中画、录后裁剪/变速编辑与崩溃恢复。
  - 内置 `QJSEngine` 快捷动作脚本（`--run-script` / `--script-file` / 自定义托盘菜单）。
- **国际化**：英文原生源码，内置简体中文翻译（`pinpix_zh_CN.ts`），支持 `--lang` 与设置界面实时切换，以及 `~/.local/share/pinpix/i18n/` 扩展语言包。

## 安装

从 [GitHub Releases](https://github.com/EPower233/PinPix/releases) 下载对应发行版安装包并校验 `SHA256SUMS`（请按发行版 Qt 6 基线选择对应的 Debian 13 或 Ubuntu 26.04 `.deb` 包，切勿混装）：

```bash
# Fedora / RHEL
sudo dnf install ./pinpix-1.0.0-1.*.rpm

# Debian 13 (Trixie)
sudo apt install ./pinpix_1.0.0-1_*_debian13.deb

# Ubuntu 26.04
sudo apt install ./pinpix_1.0.0-1_*_ubuntu2604.deb

# Arch Linux
cd packaging && makepkg -si
```

> **旧版 `pinkde` 过渡与卸载清理**：系统包卸载不会清理用户家目录。旧版 `.pinkde` 工程可直接通过「打开工程」加载；如需沿用旧配置，可将 `~/.config/pinkde/pinkde.conf` 复制为 `~/.config/pinpix/pinpix.conf`。卸载前可在「设置 → 界面」关闭开机自启，或手动删除 `~/.config/autostart/pinpix.desktop`。

首次运行建议执行环境自检：

```bash
pinpix --doctor
pinpix
```

各发行版的构建依赖、Flatpak、AppImage 与纯 Wayland 构建步骤见[打包指南（英文）](packaging/README.md)。

## 桌面兼容性

| 桌面或合成器 | 显示协议 | 默认截图后端 | 选区浮层与贴图 | 全局快捷键 |
| --- | --- | --- | --- | --- |
| **KDE Plasma 6** | Wayland | `WaylandBackend`（KWin ScreenShot2） | `wlr-layer-shell` 与 `set_input_region` | `KGlobalAccel` 或 Portal |
| **Hyprland / Sway / Niri** | Wayland | `WlrootsBackend`（`grim` 与 IPC） | `wlr-layer-shell` | XDG Portal 或合成器 |
| **GNOME / COSMIC** | Wayland | `PortalWaylandBackend` | 无边框置顶窗口 | `XDG GlobalShortcuts` |
| **XFCE / Cinnamon / MATE / i3 / Openbox / LXQt** | X11 | `X11Backend`（XCB、MIT-SHM、RandR、XFixes） | `XCB_SHAPE_SK_INPUT` | `XGrabKey` |

## 常用快捷键

| 操作 | 默认用法 |
| --- | --- |
| **启动截图** | 单击托盘图标，按已配置的全局快捷键，或运行 `pinpix --capture` |
| **智能选区** | 单击选中窗口或控件，`Tab` 切换模式，滚轮切换层级，`R` 复用上次选区，`Shift+R` 轮换历史选区，`M` 切换单屏与跨屏 |
| **微调与取色** | 方向键移动 1 像素，`Shift+方向键` 移动 10 像素，`Ctrl+方向键` 扩大选区，`Ctrl+Alt+方向键` 缩小选区。按住 `Alt` 显示放大镜。用 `WASD` 移动取样点，按 `C` 复制颜色。 |
| **形状与辅助线** | `F` 套索，`V` 多边形（`B` 切换曲线），`U` 多选区，`G` 辅助线与网格，`K` 锁定宽高比，`F2` 精确调整位置和尺寸，`Ctrl+B` 设置边框与阴影 |
| **标注与导出** | 数字键 `0` 至 `9` 切换工具，`Ctrl+Z` 撤销，`Ctrl+Y` 重做，`Enter` 执行默认操作，`Ctrl+C` 复制，`Ctrl+S` 保存，`Ctrl+Shift+S` 快速保存，`E` 打开编辑器 |
| **贴图** | `Ctrl+T` 贴图，`Ctrl+Shift+T` 实时窗口贴图。在贴图上滚动滚轮缩放，`Ctrl+滚轮` 调整透明度，`P` 切换鼠标穿透，`T` 选择文字，`L` 锁定位置和尺寸。 |
| **识别、长截图与录屏** | `Ctrl+O` 或 `Shift+C` 识别文字，`Ctrl+Shift+C` 识别并复制文字，`Q` 识别二维码或条形码，`Ctrl+L` 长截图，`Ctrl+G` 录屏，`Ctrl+P` 打印 |

## 源码构建

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

如果只需要 Wayland，可用以下命令关闭 KDE Frameworks、LayerShellQt 和 X11 支持。

```bash
cmake -S . -B build-wayland -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DPINPIX_ENABLE_KF6=OFF -DPINPIX_ENABLE_LAYERSHELL=OFF -DPINPIX_ENABLE_X11=OFF
cmake --build build-wayland
```

开发诊断与性能基准工具位于 `tools/probes/`，可通过 `-DPINPIX_BUILD_PROBES=ON` 开启构建。

## 相关文档

- [源码导读 · 从鼠标框选到 PNG 落盘](docs/SOURCE_GUIDE.zh-CN.md) — 跟踪一次截图，用 QtTest 验证取图时机，再读录屏线程与取消逻辑。
- [架构与模块说明（英文）](docs/ARCHITECTURE.md)
- [桌面与虚拟机验收清单（英文）](docs/Desktop-Verification-Checklist.md)
- [打包指南（英文）](packaging/README.md)
- [更新日志（英文）](CHANGELOG.md)
- [贡献指南（英文）](CONTRIBUTING.md)
- [安全政策（英文）](SECURITY.md)

## 许可协议

MIT License。演进自 MIT 许可的 SeaShot 项目（`f890ec4f1ca10b48fb2cac427cbcaee1c6026a39`），原作者声明完整保留于 [LICENSE](LICENSE)。
