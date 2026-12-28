# PinPix

[English](README.md) | 简体中文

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

完整构建依赖、Flatpak、AppImage 与纯 Wayland 构建指南见 [packaging/README.md](packaging/README.md)。

## 源码构建

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure
```

开发诊断与性能基准工具位于 `tools/probes/`，可通过 `-DPINPIX_BUILD_PROBES=ON` 开启构建。

## 相关文档

- [CHANGELOG.md](CHANGELOG.md)
- [CONTRIBUTING.md](CONTRIBUTING.md)
- [SECURITY.md](SECURITY.md)
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- [docs/Desktop-Verification-Checklist.md](docs/Desktop-Verification-Checklist.md)
- [packaging/README.md](packaging/README.md)

## 许可协议

MIT License。演进自 MIT 许可的 SeaShot 项目（`f890ec4f1ca10b48fb2cac427cbcaee1c6026a39`），原作者声明完整保留于 [LICENSE](LICENSE)。
