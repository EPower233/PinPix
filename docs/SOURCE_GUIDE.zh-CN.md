# 读懂 PinPix 的第一张截图

[English](SOURCE_GUIDE.md) · [中文首页](../README.zh-CN.md) · [架构与模块表](ARCHITECTURE.md)

打开一个下拉菜单，启动截图。选区浮层一出现，菜单就因失去焦点而消失。**保存下来的图片里还有菜单吗？**

先记下你的猜想。我们会从一次鼠标拖动开始，找到负责取图的代码，再用一个只会画红色和蓝色的测试后端验证答案。

这篇导读以 PinPix 1.0.0 为例。会读 C++ 的类、引用和 lambda 就可以开始。第一次接触 Qt 也没关系。文中的链接指向仓库里的文件，打开后搜索函数名即可。

| 想做什么 | 从哪里开始 |
| --- | --- |
| 先读一个短函数，暂时不编译 | [鼠标移动了五个单位](#鼠标移动了五个单位) |
| 跟着一张截图走到磁盘 | [从命令行到一张图](#从命令行到一张图) |
| 没有 Linux 图形桌面，想动手验证 | [让测试画出答案](#让测试画出答案) |
| 已经熟悉线程与条件变量 | [再读一次录屏](#再读一次录屏) |

## 鼠标移动了五个单位

打开 [SelectionModel.h](../src/core/SelectionModel.h)，找到 `dragExceedsClickThreshold`。先把 `QPointF` 当作一对浮点数。按下的位置是 `(100, 100)`，默认阈值是 `4.0`。下面三次松手，哪些会进入矩形拖选分支？哪些能得到有效矩形？

| 松手位置 | 水平位移 | 垂直位移 |
| --- | ---: | ---: |
| `(104, 104)` | 4 | 4 |
| `(105, 100)` | 5 | 0 |
| `(95, 102)` | −5 | 2 |

读 [SelectionModel.cpp](../src/core/SelectionModel.cpp) 的这一行。`qAbs` 取绝对值。

```cpp
return qAbs(a.x() - b.x()) > threshold || qAbs(a.y() - b.y()) > threshold;
```

再打开 [Overlay.cpp](../src/overlay/Overlay.cpp)，在 `Overlay::mouseReleaseEvent` 里搜 `SelectionResult result;`，看普通矩形分支怎样使用这个返回值。

<details>
<summary>展开核对三次松手的结果</summary>

1. 两个方向都恰好是 4，严格大于不成立。程序会查看智能选区是否命中了目标，有可能选中整个窗口。
2. 水平移动 5，超过阈值。但矩形高度是 0，宽高检查让函数提前返回，没有发出 `selectionFinished`。
3. 向左移动 5、向下移动 2。`normalizeDragRect` 取两端的最小和最大坐标，得到宽 5、高 2 的矩形。两边都至少为 2，通过检查。若浮层原点为 `(0, 0)`，左上角是 `(95, 100)`。

</details>

把这两个判断分开，调试时就知道该在哪儿停。想改变点击的灵敏度，先看 `SelectionModel`。想知道为什么一条水平线没有变成选区，去看 `Overlay`。前者的测试在 [tst_selection.cpp](../tests/tst_selection.cpp)，后者可以对照 [TestOverlaySelection.cpp](../tests/TestOverlaySelection.cpp) 的 `degenerateDragClearsStaleHover`。

## 从命令行到一张图

选一条容易追踪的路径。当前屏幕、普通矩形、默认就地标注，不刷新画面，不画任何东西，最后按 Enter。下面这条命令指定 PNG 文件并关闭复制，这样可以只追踪文件输出。

```bash
out=$(mktemp -d)
pinpix --capture --no-copy --save "$out/shot.png"
```

实际操作需要已安装的 PinPix、可用的 Linux 图形会话和截图权限。拖出矩形并按 Enter，成功后终端会打印 `CAPTURE ok` 和 `SAVED`。图像留在刚创建的临时目录中。想试试开头的菜单，可以在 `--capture` 后加 `--delay 3`，趁倒计时展开菜单。没有图形桌面也可以直接[跑测试](#让测试画出答案)。

```mermaid
sequenceDiagram
    participant A as Application
    participant B as CaptureBackend
    participant O as Overlay
    participant S as Settings
    A->>B: captureRect(geometry, callback)
    B-->>A: CaptureImage
    A->>O: startSelection(image)
    Note over O: 显示浮层，等待鼠标操作
    O->>A: selectionFinished(result)
    A->>O: beginAnnotating(result)
    Note over O: 按 Enter 确认
    O->>A: annotationConfirmed(result, Plain)
    A->>O: layeredCapture() / annotatedCapture()
    O-->>A: 图层与渲染后的像素
    A->>S: saveImage(path, image, ...)
```

图中箭头表示控制或数据传递。判断某一步是否跨线程，需要看具体实现。

### 先找运行这次截图的进程

在 [main.cpp](../src/main.cpp) 里搜 `options.capture`、`options.saveTo` 和 `options.noCopy`。跳到文件末尾，跟进 [Application.cpp](../src/app/Application.cpp) 的 `Application::run` 和 `isOneShot`。

| 命令 | 应该跟哪条路径 |
| --- | --- |
| `pinpix --capture` | 优先转发给已有常驻进程。没有接收者时，当前进程启动常驻模式并处理请求 |
| `pinpix --capture --no-copy --save …` | 当前进程安排一次交互截图。给 `startCapture` 下断点时选这条 |
| `pinpix --rect 100,100,64,48 --no-copy --save …` | 直接进入 `runNonInteractiveCapture`，跳过鼠标框选 |

第二条路径有两行值得停下来读。

```cpp
QTimer::singleShot(0, this, &Application::startCapture);
return QCoreApplication::exec();
```

第一行安排 Qt 尽快回调 `startCapture`。第二行进入事件循环，Qt 从这里开始分发定时器、鼠标和键盘事件。调试器停在 `exec()` 时，直接继续运行到 `startCapture` 断点，比逐行走进 Qt 内部更容易看到业务代码。

### 菜单消失之前，像素已经到了哪里

`Application` 的实现分散在几个文件中。打开 [ApplicationCapture.cpp](../src/app/ApplicationCapture.cpp)，从 `startCapture` 的 `m_backend->captureRect(` 往下读。

- `interactiveGeometry()` 先确定要冻结的屏幕范围。此时用户还没画矩形。
- [CaptureBackend.h](../src/backend/CaptureBackend.h) 把 `ImageCallback` 定义成 `std::function<void(const CaptureImage&)>`。后端通过它交回图像。实现可以当场调用回调，也可以稍后交付。
- 成功回调中，`startSelection(image)` 才把图片交给 [Overlay](../src/overlay/Overlay.cpp)。它先在 `setFrozenFrame` 保存像素，再显示浮层。

**所以，只要后端取图时菜单仍在，确认时就能保留它。** 即使浮层拿到焦点后菜单关闭，裁剪用的也是取到的那一帧。若桌面在后端取图前就关闭了菜单，这条路径也无法找回它。

读回调时顺便看这行保护条件。

```cpp
if (!guard || guard->m_captureGeneration != generation) { return; }
```

`guard` 是 `QPointer<Application>`，对象销毁后会变空。`generation` 是 lambda 按值捕获的请求编号。即使应用还活着，取图请求也可能已经取消。此时由第二个判断挡住迟到的旧画面。在同一文件的 `wireOverlay` 里找 `selectionCancelled`，看看谁改变了编号。

### 松开鼠标和按下 Enter 分别做了什么

在 [Overlay.h](../src/overlay/Overlay.h) 里找到 `signals:`。Qt 的信号描述“发生了什么”，`connect` 登记收到信号时要调用的函数或 lambda。追踪 `emit` 最实用的方法是搜索对应的 `&类名::信号名`。

| 操作 | [Overlay.cpp](../src/overlay/Overlay.cpp) 发出 | [Application::wireOverlay](../src/app/ApplicationCapture.cpp) 接收后 |
| --- | --- | --- |
| 松开鼠标 | `selectionFinished(result)` | `handleSelection` 保存选区。已有冻结帧时调用 `beginAnnotating`，可以继续调整或画图 |
| 按 Enter | `confirm(ConfirmAction::Plain)` 发出 `annotationConfirmed` | 记录最终选区和动作，进入 `finishSelectionPhase` |

这里有个容易错过的 C++ 细节。`Overlay::confirm` 在发信号前先复制了一份选区。

```cpp
const auto confirmed = m_selection;
emit annotationConfirmed(confirmed, action);
```

同线程的直接连接可以在 `emit` 返回前执行接收函数。假如第一个接收者调用 `stopSelection()` 清空了成员，第二个接收者还应该读到原来的矩形。局部副本让传给接收者的引用在这次同步分发中保持有效。[directConnectionRetainsSelection](../tests/TestOverlayLayers.cpp) 就把这两个接收者按顺序连了起来。

### 一块选区，三种数据

回到 [ApplicationCapture.cpp](../src/app/ApplicationCapture.cpp) 的 `finishSelectionPhase`。看看它在 `stopAllOverlays()` 清理现场之前取走了什么。

| 数据 | 它能回答的问题 |
| --- | --- |
| [`SelectionResult`](../src/core/Types.h) | 用户选中了哪里？`logicalRect` 记录桌面上的逻辑坐标，里面还没有图片 |
| [`LayeredImage`](../src/editor/LayeredImage.h) | 以后还能移动箭头吗？`base` 保留裁出的底图，`layers` 保留可编辑的标注，`scale` 把标注坐标映射到像素 |
| [`CaptureImage`](../src/core/Types.h) | 这次拿到了哪些像素？`image` 是 `QImage`，另有缩放倍率和错误信息。`ok()` 同时检查错误为空、图像非空 |

在 [OverlayAnnotation.cpp](../src/overlay/OverlayAnnotation.cpp) 并排看 `layeredCapture` 和 `annotatedCapture`。前者从冻结的物理帧裁出底图，后者通过 [LayeredImage::render](../src/editor/LayeredImage.cpp) 合成标注，再做光标、形状和样式等处理。这里即使没画任何标注，也会经过这条导出路径。

**算一道 125% 缩放题。** 假设冻结帧的 `scale` 是 1.25，选区在浮层内的左上角为 `(100, 100)`，逻辑宽高为 `64 × 48`，完全位于同一屏内，边框、阴影和留白均为零。`layeredCapture` 将左右边界分别换算成物理坐标，得到 `125` 和 `205`。上下边界是 `125` 和 `185`。最终 PNG 是 **80 × 60 像素**。

为什么读代码时要关心“分别”两个字？把左边界改为 1，宽度改为 5。左右边界乘 1.25 再各自取整，宽度是 `8 − 1 = 7`。直接把宽度乘 1.25 再取整会得到 6。排查差一列像素的问题时，先看坐标原点和取整顺序。

最后跟到 `Application::finishCapture`。这里 `--no-copy` 使 `wantsCopy` 为假，`--save` 给出 `savedPath`。[Settings::saveImage](../src/config/SettingsStorage.cpp) 根据后缀选择 PNG 编码器，检查 `QImageWriter::write` 的结果，再检查 `QSaveFile::commit`。想追踪保存失败的原因，在这两处和 `SAVE_ERROR` 输出处设断点。

## 让测试画出答案

打开 [tst_application.cpp](../tests/tst_application.cpp)，先搜 `class ChangingBackend`，再找它的 `void captureRect`。测试可以把这个后端传给 `Application`，不用接入真实桌面。它第一次取图填红色，以后每次都填蓝色。

```cpp
image.image.fill(++captures == 1 ? Qt::red : Qt::blue);
```

读 `freezesBeforeOverlayCanDismissMenu`，先找最后三个 `QCOMPARE`。它们要求取图次数为 1、保存尺寸随倍率变化、中心像素为红色。再向上找 `beforeCapture`，它记录取图时浮层是否已经可见。**红色证明成片来自第一帧，浮层可见性检查证明获取这一帧的时机正确。**

这组测试直接把选区交给 `handleSelection`，覆盖 100%、125%、200% 缩放以及开启和关闭标注。旁边的 `cancelledCaptureDoesNotReopenFromLateFrame` 则在浮层还没显示时直接发出 `selectionCancelled()`，模拟取消早于首帧返回的情形。真实桌面怎样处理菜单焦点和截图权限，还需在对应桌面验证。

### 在 Linux 上运行

从仓库根目录执行。先按[构建指南](../packaging/README.md)准备依赖。`offscreen` 让 Qt 在内存里创建界面，以下用例无需操作真实桌面。用已有构建目录时可跳过配置，并按实际目录名替换 `build`。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target tst_selection tst_application -j 4
QT_QPA_PLATFORM=offscreen ./build/tests/tst_selection distinguishesClickFromDrag
QT_QPA_PLATFORM=offscreen PINPIX_NO_FIRST_RUN_ASK=1 ./build/tests/tst_application \
  captureWithSaveBypassesResident \
  freezesBeforeOverlayCanDismissMenu \
  cancelledCaptureDoesNotReopenFromLateFrame
```

第一次构建会编译共用的静态库 `pinpix_core`。[src/CMakeLists.txt](../src/CMakeLists.txt) 定义库和主程序，[tests/CMakeLists.txt](../tests/CMakeLists.txt) 把测试链接到同一份库。这里直接给 QtTest 可执行文件传函数名，便于只跑正在读的那几段代码。

| 在输出中找 | 读完应该能解释 |
| --- | --- |
| `distinguishesClickFromDrag` | 什么位移会被视为拖动 |
| `captureWithSaveBypassesResident` | 为什么临时模拟的常驻服务没有接到请求，文件却保存成功 |
| `freezesBeforeOverlayCanDismissMenu(1.25-annotate)` | 为什么中心是红色，尺寸是 80 × 60 |
| `cancelledCaptureDoesNotReopenFromLateFrame` | 怎样让延迟 30 ms 返回的旧帧失效，同时允许下一次截图 |

想单步调试，可以在 IDE 中把 `build/tests/tst_application` 设为可执行文件，只传 `freezesBeforeOverlayCanDismissMenu:1.25-annotate`，沿用上面的环境变量。断点依次设在 `Application::startCapture`、`ChangingBackend::captureRect`、`Application::handleSelection` 和 `Settings::saveImage`。这个用例直接调用 `startCapture`，不会经过命令行解析。

### 第一次改动只加一条测试

回到 [tst_selection.cpp](../tests/tst_selection.cpp)。在 `TestSelection` 的 `private slots:` 下面，与 `distinguishesClickFromDrag` 并列加入下面的函数。`QVERIFY` 要求括号里的条件成立。

```cpp
  void dragThresholdBoundary() {
    const QPointF start(100, 100);
    QVERIFY(!dragExceedsClickThreshold(start, QPointF(104, 104)));
    QVERIFY(dragExceedsClickThreshold(start, QPointF(105, 100)));
    QVERIFY(dragExceedsClickThreshold(start, QPointF(95, 102)));
  }
```

```bash
cmake --build build --target tst_selection -j 4
QT_QPA_PLATFORM=offscreen ./build/tests/tst_selection dragThresholdBoundary
```

先确认测试通过。再预测一下，如果有人把 `>` 改成 `>=`，哪条断言会先失败？第一条。现有用例没有恰好落在阈值上的输入，这条新测试补上了它。第二条只检验是否越过阈值，矩形高度仍由调用者检查。

## 再读一次录屏

录屏会把时间也引入问题。读下面三段时，试着回答“现在可以对调用者承诺什么”。

### 收到回复，能说已经录上了吗

从 [ActionRouter::sendRecordToExistingInstance](../src/app/ActionRouter.cpp) 读起。已有进程接到录屏请求后，先调用 [RecordingController::reserveRecordingRequest](../src/app/RecordingController.cpp) 尝试预留本次请求。预留成功才回送 `OK\n`，随后派发命令。

- `Accepted` 说明对方接下请求，用户可能还没选区。
- `Rejected` 表示明确拒绝，例如已有录屏正在收尾。
- `Unconfirmed` 表示没拿到有效确认，例如超时或只收到没有换行的 `OK`。此时自动重试可能重复开录。
- `NoServer` 让 [Application::run](../src/app/Application.cpp) 尝试由本进程提供服务并启动录制。

`--record-stop` 走另一条单向转发路径。看到 `RECORD_STOP_FORWARDED` 后，要判断录制是否真正停止，还得观察接收方。

### 松手后马上停止，谁拦住迟到的回调

在 [Application::handleSelection](../src/app/ApplicationCapture.cpp) 找 `isRecordIntent()`。选区浮层需要先退场，录制稍后才会启动。在 [RecordingController.cpp](../src/app/RecordingController.cpp) 按下面的顺序追踪这个空隙。

1. `beginRecordTransition` 保存请求并返回编号。
2. 用户在退场期间发出停止命令。`stopRecording` 通过 `cancelRecordTransition` 取消挂起的请求并改变编号。
3. 旧回调仍有机会运行。`beginTransitionedRecording` 检查挂起状态与编号，返回 `Cancelled`，不启动录制。

这和截图的 `m_captureGeneration` 是同一种思路。[TestRecordingV2.cpp](../tests/TestRecordingV2.cpp) 主动在停止后调用旧回调，稳定地覆盖了这个时序，无需手动抢按快捷键。

### 写线程赶不上时，图像放在哪里

打开 [GifRecorder.cpp](../src/record/GifRecorder.cpp)。文件名沿用了 GIF，MP4 和动态 WebP 也会经过这里。第一帧由写线程在初始化时直接写入。后续帧可以从这几处读起。

| 找到 | 观察 |
| --- | --- |
| `onFrame` | 有空间才把图像和时间放进 `m_frameQueue`，入队后唤醒写线程。队列已满就丢弃新帧 |
| `m_writerCv.wait` | 写线程等到有帧、要求停止或中止。锁内取出队首，离开锁的作用域后再编码 |
| `writeFrameAtTimeOn` | 用时间和帧率计算帧序号，跳过的时间段可以用上一帧补齐 |
| `stop` 与 `onWriterFinished` | 正常停止先通知写线程，等积压帧处理完再收尾。延迟导出模式下仍可能需要选择最终格式 |

**算一下队列里能放几帧。** `beginRecording` 按每像素 4 字节、约 48 MiB 的预算估算，再把帧数限制在 3 到 12 之间。1920 × 1080 时能排 6 帧。3840 × 2160 时下限仍是 3 帧，光这三帧就约 95 MiB。所以 48 MiB 不能当作进程内存上限。

还有一处容易忽略的缓冲。打开 [GifEncoder::writeFrame](../src/record/GifEncoder.cpp)，找 `writeAll` 里的 `drainUntil(0)`。数据从队列取出后，仍可能积压在 `QProcess` 的写缓冲区。这里循环检查 `bytesToWrite()`，直到待写字节归零或报告错误。想验证这件事，读 [writeFrameDrainsAllPendingBytesWithoutEventLoop](../tests/tst_gifencoder.cpp)。

### 验证进阶路径

```bash
cmake --build build --target TestOverlayLayers TestActionRouter TestRecordingV2 -j 4
QT_QPA_PLATFORM=offscreen ./build/tests/TestOverlayLayers \
  directConnectionRetainsSelection highDpiPreviewPreservesOnePhysicalPixelStripes
QT_QPA_PLATFORM=offscreen ./build/tests/TestActionRouter \
  recordValidatorRejectsConcurrentRequestSynchronously
QT_QPA_PLATFORM=offscreen ./build/tests/TestRecordingV2 \
  stopCancelsPendingTransitionAndCountdown
```

前两个函数来自 [TestOverlayLayers.cpp](../tests/TestOverlayLayers.cpp)。第一个检查同步分发期间选区是否还在，第二个检查 200% 缩放时黑白单像素条纹有没有被平均成灰色。对照 [OverlayPaint.cpp](../src/overlay/OverlayPaint.cpp) 的 `drawFrozenFrame` 就能找到预览使用的原始物理帧。后两条命令分别验证[录屏回执](../tests/TestActionRouter.cpp)和[停止时序](../tests/TestRecordingV2.cpp)。

## 挑一个你想改的功能

| 想弄清的问题 | 入口 | 对照测试 |
| --- | --- | --- |
| 为什么换了桌面，截图方式也变了？ | [BackendFactory::resolve](../src/backend/BackendFactory.cpp) | [resolveAllLinuxWaylandDesktops](../tests/TestPlatformBackends.cpp) |
| 截图送进编辑器，再贴到桌面，标注还能改吗？ | [LayeredImage](../src/editor/LayeredImage.h) | [captureToEditorToPin](../tests/TestLayerWorkflow.cpp) |
| 长截图往回滚了一点，怎么避免重复拼接？ | [ScrollStitcher](../src/scroll/ScrollStitcher.cpp) | [partialReturnDoesNotDuplicateRows](../tests/tst_scrollstitcher.cpp) |
| 导入别人的配置，原有密钥怎么处理？ | [Settings::importFromJson](../src/config/SettingsStorage.cpp) | [exportJsonExcludesApiKeyByDefault](../tests/tst_settings.cpp) |

选一行，先读测试的最后一个断言。改一个输入，写下你预测的结果，再回到实现里找依据。需要看模块之间的关系时，翻[架构指南](ARCHITECTURE.md)。准备提交改动时，参考[贡献指南](../CONTRIBUTING.md)。
