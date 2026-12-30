# PinPix for Windows x64 · Preview 4

[下载预发布版 / Download Preview 4](https://github.com/EPower233/PinPix/releases/tag/v1.0.0-win-preview.4)

## 使用方法

这是未签名的 Windows x64 测试版本。先从系统托盘退出旧版，将 `PinPix-Windows-x64-Preview4.zip` 完整解压到新目录，双击 `PinPix.exe`。程序会沿用已有设置，默认截图快捷键为 `Ctrl+Alt+P`。

打开随包的 `滚动测试页.html`，框选卡片后按 `Ctrl+L`，将鼠标移到页面内，向上或向下滚动。点击浮条上的“完成”结束。查看原图时，同张卡片内的三个编号应相同，相邻卡片的编号应连续。反馈问题时请注明 Windows 版本、显示缩放和复现步骤，附图前请遮挡隐私。

本版重点测试长截图。系统音频、麦克风、摄像头和按键提示尚未接入。安装包不含 FFmpeg、OCR 引擎或 AI 模型。无声录屏需另备 `ffmpeg.exe` 和 `ffprobe.exe`。

## Build on Windows

This tag contains the source for the unsigned Windows x64 preview. Exit any running preview before trying a new build. The download includes the runtime DLLs, Qt plugins, license notices and an offline page for checking scroll alignment.

In an MSYS2 CLANG64 shell, install CMake, Ninja, Clang, LLVM tools, Qt 6 Base, ZXing-C++ and zlib. The preview build used Clang 22.1.8, Qt 6.11.2, ZXing-C++ 3.0.2 and zlib 1.3.2. From the source root run

```sh
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_RC_COMPILER=llvm-windres -DCMAKE_PREFIX_PATH="$MINGW_PREFIX" \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_EXE_LINKER_FLAGS="-Wl,-s" \
  -DPINPIX_WIN_TESTS=ON
cmake --build build --parallel 4 --target pinpix
./build/src/PinPix.exe --version
```

For the focused offscreen regression checks, build the relevant targets and run

```sh
cmake --build build --parallel 4 --target tst_scrollstitcher TestScrollTiming TestScrollAndStitch tst_application
export QT_QPA_PLATFORM=offscreen
ctest --test-dir build -R '^(tst_scrollstitcher|TestScrollTiming|TestScrollAndStitch)$' --output-on-failure
./build/tests/tst_application.exe residentCaptureActionsFinishScrollWithoutOpeningAnotherOverlay \
  scrollPartialPromptCanResumeOrKeep untimedOneShotMustHaveControls scrollWindowCloseWaitsForCaptureToStop \
  scrollResetNeedsTwoDeliberateActions scrollResetConfirmationExpiresOnFocusLossOrRestart \
  scrollStatusDragStaysOutsideSelection scrollPreviewConsumesClickAndStaysCollapsed \
  scrollUsesThirtyMinuteFallback scrollCliManualSelectionAndAutoRefreshCancelInFlight
```

The focused checks passed. Separate offscreen checks still fail during home-directory setup in `TestLayerWorkflow`, copying after mosaic or blur in `TestLayerEditor`, and copying selected text in `TestPinGestures`. Check the saved image and clipboard before sharing.

See [third-party source downloads](THIRD-PARTY-SOURCES.md) and the `licenses` directory in the binary package.
