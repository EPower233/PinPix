# Following a screenshot through PinPix

[简体中文](SOURCE_GUIDE.zh-CN.md) · [README](../README.md) · [Architecture and module map](ARCHITECTURE.md)

Open a drop-down menu and start a screenshot. As soon as the selection overlay appears, the menu loses focus and disappears. **Will the menu show up in the saved image?**

Make a prediction. We'll follow a mouse drag back to the code that captures the screen, then check the answer with a test backend that can paint just two colors, red and blue.

This guide follows PinPix 1.0.0. If you're comfortable with C++ classes, references, and lambdas, you're ready to start. No Qt experience is required. The links open files in the repository. Search each file for the function name as you go.

| What you'd like to do | Where to start |
| --- | --- |
| Read a short function before building anything | [Move the mouse five units](#move-the-mouse-five-units) |
| Follow a screenshot all the way to disk | [From the command line to a PNG](#from-the-command-line-to-a-png) |
| Try it without a Linux desktop | [Let the test paint the answer](#let-the-test-paint-the-answer) |
| Put your knowledge of threads and condition variables to work | [Follow a screen recording](#follow-a-screen-recording) |

## Move the mouse five units

Open [SelectionModel.h](../src/core/SelectionModel.h) and find `dragExceedsClickThreshold`. For now, think of `QPointF` as a pair of floating-point numbers. You press the mouse button at `(100, 100)`. The default threshold is `4.0`. Which of these release points take you into the rectangular drag branch? Which give you a valid rectangle?

| Release point | Horizontal displacement | Vertical displacement |
| --- | ---: | ---: |
| `(104, 104)` | 4 | 4 |
| `(105, 100)` | 5 | 0 |
| `(95, 102)` | −5 | 2 |

Read this line in [SelectionModel.cpp](../src/core/SelectionModel.cpp). `qAbs` returns the absolute value.

```cpp
return qAbs(a.x() - b.x()) > threshold || qAbs(a.y() - b.y()) > threshold;
```

Now open [Overlay.cpp](../src/overlay/Overlay.cpp). Search for `SelectionResult result;` in `Overlay::mouseReleaseEvent` and see how the ordinary rectangle branch uses that return value.

<details>
<summary>Check your answers for all three release points</summary>

1. Both displacements are exactly 4, so neither passes the strict greater-than test. PinPix checks whether smart selection found a target. You might end up selecting an entire window.
2. Moving 5 units horizontally clears the threshold. But the rectangle has zero height, so the size check causes an early return before `selectionFinished` can fire.
3. You move 5 units left and 2 down. `normalizeDragRect` takes the minimum and maximum coordinates of the two points, giving a rectangle 5 units wide and 2 high. Both dimensions meet the minimum of 2. If the overlay starts at `(0, 0)`, the top-left corner is `(95, 100)`.

</details>

Keeping these two checks separate helps you choose a breakpoint. To adjust click sensitivity, start with `SelectionModel` and its tests in [tst_selection.cpp](../tests/tst_selection.cpp). To see why a horizontal line never becomes a selection, look at `Overlay` alongside `degenerateDragClearsStaleHover` in [TestOverlaySelection.cpp](../tests/TestOverlaySelection.cpp).

## From the command line to a PNG

Let's take a simple path through the code. Capture the current screen, drag a rectangle, and use the default in-place annotation mode. Leave the frame as it is, skip drawing, and press Enter. The command specifies a PNG file and disables clipboard copying so we can follow just the file output.

```bash
out=$(mktemp -d)
pinpix --capture --no-copy --save "$out/shot.png"
```

You can follow along just by reading the code. To run the command, you'll need PinPix installed, a graphical Linux session, and permission to capture the screen. To try the menu experiment, add `--delay 3` after `--capture`, run the command, then open the menu during the three-second delay. We'll follow the original command without the delay.

On success, the terminal prints `CAPTURE ok` and `SAVED`. The image stays in the temporary directory you just created. Without a desktop, you can [run the tests](#let-the-test-paint-the-answer) to reproduce the key steps.

```mermaid
sequenceDiagram
    participant A as Application
    participant B as CaptureBackend
    participant O as Overlay
    participant S as Settings
    A->>B: captureRect(geometry, callback)
    B-->>A: CaptureImage
    A->>O: startSelection(image)
    Note over O: Show the overlay and wait for mouse input
    O->>A: selectionFinished(result)
    A->>O: beginAnnotating(result)
    Note over O: Press Enter to confirm
    O->>A: annotationConfirmed(result, Plain)
    A->>O: layeredCapture() / annotatedCapture()
    O-->>A: Layers and rendered pixels
    A->>S: saveImage(path, image, ...)
```

The arrows show how control or data moves between objects. To see whether a step crosses a thread boundary, check its implementation.

### Find the process handling the screenshot

Search [main.cpp](../src/main.cpp) for `options.capture`, `options.saveTo`, and `options.noCopy`. Jump to the end of the file, then follow `Application::run` and `isOneShot` in [Application.cpp](../src/app/Application.cpp).

| Command | Path to follow |
| --- | --- |
| `pinpix --capture` | PinPix first tries to forward the request to a running instance. If nobody is listening, the current process enters resident mode and handles the request. |
| `pinpix --capture --no-copy --save …` | The current process schedules a single interactive capture. Use this command for a breakpoint in `startCapture`. |
| `pinpix --rect 100,100,64,48 --no-copy --save …` | PinPix goes straight to `runNonInteractiveCapture`, skipping mouse selection. |

Two lines on the second path are worth a closer look.

```cpp
QTimer::singleShot(0, this, &Application::startCapture);
return QCoreApplication::exec();
```

The first line asks Qt to call `startCapture` as soon as possible. The second enters the event loop, where Qt dispatches timer, mouse, and keyboard events. When the debugger reaches `exec()`, resume execution until you hit the breakpoint in `startCapture`. That saves you a long trip through Qt's internals.

### Where are the pixels when the menu disappears?

Several files implement `Application`. Open [ApplicationCapture.cpp](../src/app/ApplicationCapture.cpp) and read from `m_backend->captureRect(` in `startCapture`.

- `interactiveGeometry()` determines which part of the screen to freeze. The user has yet to draw a rectangle.
- [CaptureBackend.h](../src/backend/CaptureBackend.h) defines `ImageCallback` as `std::function<void(const CaptureImage&)>`. The backend delivers the image through this callback, either immediately or later.
- Once the callback receives a valid image, `startSelection(image)` passes it to the [overlay](../src/overlay/Overlay.cpp). The overlay stores the pixels in `setFrozenFrame` before showing itself.

**If the menu is still visible when the backend captures the screen, you can keep it in your screenshot.** The crop uses that frozen frame even if the menu closes when the overlay takes focus. If the desktop closes the menu before the backend captures the screen, this path has no way to recover it.

While you're in the callback, look at this guard.

```cpp
if (!guard || guard->m_captureGeneration != generation) { return; }
```

`guard` is a `QPointer<Application>` that becomes null when the object is destroyed. The lambda captures the request number, `generation`, by value. A request can become obsolete while the application keeps running. The second check discards a late frame from that request. Look for `selectionCancelled` in `wireOverlay` in the same file to see who changes the number.

### What happens on mouse release and on Enter?

Find `signals:` in [Overlay.h](../src/overlay/Overlay.h). A Qt signal describes something that happened. A call to `connect` registers a function or lambda to run when the signal fires. To trace an `emit`, search for the corresponding `&ClassName::signalName`.

| Action | What [Overlay.cpp](../src/overlay/Overlay.cpp) emits | What happens through [Application::wireOverlay](../src/app/ApplicationCapture.cpp) |
| --- | --- | --- |
| Release the mouse button | `selectionFinished(result)` | `handleSelection` stores the selection. With a frozen frame available, it calls `beginAnnotating` so you can adjust the selection or draw on it. |
| Press Enter | `confirm(ConfirmAction::Plain)` emits `annotationConfirmed` | The application records the final selection and action, then enters `finishSelectionPhase`. |

Here's a C++ detail that's easy to miss. `Overlay::confirm` copies the selection before emitting the signal.

```cpp
const auto confirmed = m_selection;
emit annotationConfirmed(confirmed, action);
```

With a direct connection on the same thread, a receiver can run before `emit` returns. Suppose the first receiver calls `stopSelection()` and clears the member. The second receiver should still see the original rectangle. The local copy keeps the reference to that selection valid throughout synchronous delivery. [directConnectionRetainsSelection](../tests/TestOverlayLayers.cpp) connects those two receivers in exactly that order.

### One selection, three data types

Return to `finishSelectionPhase` in [ApplicationCapture.cpp](../src/app/ApplicationCapture.cpp). See what it retrieves before `stopAllOverlays()` clears the overlays.

| Type | Question it answers |
| --- | --- |
| [`SelectionResult`](../src/core/Types.h) | Where did the user select? `logicalRect` holds the rectangle in logical desktop coordinates. The selection itself contains no pixels. |
| [`LayeredImage`](../src/editor/LayeredImage.h) | Can I still move an arrow later? `base` holds the cropped image, `layers` keeps the annotations editable, and `scale` maps annotation coordinates to pixels. |
| [`CaptureImage`](../src/core/Types.h) | Which pixels did we get? `image` holds a `QImage`. The result also carries a scale factor and error information. `ok()` requires an empty error string and a non-null image. |

Compare `layeredCapture` and `annotatedCapture` in [OverlayAnnotation.cpp](../src/overlay/OverlayAnnotation.cpp). The first crops the base image from the frozen frame at its physical resolution. The second calls [LayeredImage::render](../src/editor/LayeredImage.cpp) to composite the annotations, then handles the cursor, shape, styling, and other details. The export takes this path even when you draw nothing.

**Try the math at 125% scaling.** Suppose the frozen frame has `scale = 1.25` and the selection starts at `(100, 100)` within the overlay. It measures `64 × 48` logical units, fits on one screen, and has zero padding, border, and shadow. `layeredCapture` converts the left and right edges to physical coordinates separately, giving `125` and `205`. The top and bottom edges are `125` and `185`. The resulting PNG measures **80 × 60 pixels**.

Why does “separately” matter? Move the left edge to 1 and set the width to 5. Multiply each edge by 1.25 and round each result. The width is `8 − 1 = 7`. Scaling and rounding the width directly gives 6. If you're chasing a missing or extra column of pixels, check the coordinate origin and the order of rounding first.

Finally, follow `Application::finishCapture`. Here `--no-copy` makes `wantsCopy` false, and `--save` supplies `savedPath`. [Settings::saveImage](../src/config/SettingsStorage.cpp) selects the PNG encoder from the file extension, checks the result of `QImageWriter::write`, then checks `QSaveFile::commit`. To diagnose a failed save, set breakpoints at both checks and where PinPix prints `SAVE_ERROR`.

## Let the test paint the answer

Open [tst_application.cpp](../tests/tst_application.cpp). Search for `class ChangingBackend`, then find its `void captureRect` method. The test can pass this backend to `Application` without connecting to a real desktop. It fills the first frame with red and every subsequent frame with blue.

```cpp
image.image.fill(++captures == 1 ? Qt::red : Qt::blue);
```

In `freezesBeforeOverlayCanDismissMenu`, look at the last three `QCOMPARE` calls first. They require exactly one capture, a saved image size that varies with the scale factor, and a red center pixel. Now look up at `beforeCapture`, which records whether the overlay was already visible at capture time. **Red tells us the saved image came from the first frame. The visibility check tells us whether PinPix captured it before the overlay appeared.**

These tests pass the selection directly to `handleSelection`. They cover 100%, 125%, and 200% scaling with annotation both enabled and disabled. A nearby test, `cancelledCaptureDoesNotReopenFromLateFrame`, emits `selectionCancelled()` directly while the overlay is still hidden to simulate cancellation before the first frame arrives. Menu focus and capture permissions still need testing on each real desktop.

### Run the tests on Linux

Install the dependencies listed in the [build guide](../packaging/README.md), then run these commands from the repository root. The `offscreen` platform lets Qt create the interface in memory, so these tests can run without a desktop. If you already have a configured build directory, skip the first command and substitute your directory for `build`.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target tst_selection tst_application -j 4
QT_QPA_PLATFORM=offscreen ./build/tests/tst_selection distinguishesClickFromDrag
QT_QPA_PLATFORM=offscreen PINPIX_NO_FIRST_RUN_ASK=1 ./build/tests/tst_application \
  captureWithSaveBypassesResident \
  freezesBeforeOverlayCanDismissMenu \
  cancelledCaptureDoesNotReopenFromLateFrame
```

The first build compiles `pinpix_core`, the static library shared by the application and tests. [src/CMakeLists.txt](../src/CMakeLists.txt) defines the library and executable. [tests/CMakeLists.txt](../tests/CMakeLists.txt) links the tests against the same library. Passing function names directly to a QtTest executable lets you run just the cases you're reading.

| Look for this in the output | What you should be able to explain |
| --- | --- |
| `distinguishesClickFromDrag` | How far the mouse has to move to count as a drag |
| `captureWithSaveBypassesResident` | Why the file saves successfully even though the mock resident service receives no request |
| `freezesBeforeOverlayCanDismissMenu(1.25-annotate)` | Why the center pixel is red and the image measures 80 × 60 |
| `cancelledCaptureDoesNotReopenFromLateFrame` | How PinPix discards an old frame that arrives 30 ms late while allowing the next capture |

To step through one case in your IDE, set the executable to `build/tests/tst_application`, pass `freezesBeforeOverlayCanDismissMenu:1.25-annotate` as the only argument, and keep the environment variables above. Set breakpoints in `Application::startCapture`, `ChangingBackend::captureRect`, `Application::handleSelection`, and `Settings::saveImage`, in that order. This test calls `startCapture` directly, bypassing command-line parsing.

### Make your first change a single test

Return to [tst_selection.cpp](../tests/tst_selection.cpp). Under `private slots:` in `TestSelection`, add this function alongside `distinguishesClickFromDrag`. `QVERIFY` checks that the expression in parentheses is true.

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

First, check that the test passes. Then make a prediction. If someone changes `>` to `>=`, which assertion fails first? The first one. The existing cases leave out inputs exactly on the threshold, and this test fills that gap. The second assertion checks only whether the movement clears the threshold. The caller still checks the rectangle's height.

## Follow a screen recording

Recording adds a time dimension. As you read the next three sections, keep asking what PinPix can promise the caller at that moment.

### Does a reply mean recording has started?

Start with [ActionRouter::sendRecordToExistingInstance](../src/app/ActionRouter.cpp). A running instance calls [RecordingController::reserveRecordingRequest](../src/app/RecordingController.cpp). If the reservation succeeds, the instance replies with `OK\n` and then dispatches the command.

- `Accepted` means the other process has taken the request. The user may still be choosing a region.
- `Rejected` is an explicit refusal. For example, a previous recording may still be finishing up.
- `Unconfirmed` means the sender received no valid acknowledgment. The request may have timed out, or the reply may have been `OK` without a newline. An automatic retry could start a second recording.
- `NoServer` prompts [Application::run](../src/app/Application.cpp) to try to start the service and record in the current process.

`--record-stop` follows a separate, one-way forwarding path. Once you see `RECORD_STOP_FORWARDED`, check the receiving process to find out whether recording actually stopped.

### What if you stop as soon as you release the mouse?

Find `isRecordIntent()` in [Application::handleSelection](../src/app/ApplicationCapture.cpp). The selection overlay needs time to disappear before recording starts. Follow that interval through [RecordingController.cpp](../src/app/RecordingController.cpp).

1. `beginRecordTransition` stores the request and returns its number.
2. The user sends a stop command while the overlay is closing. `stopRecording` calls `cancelRecordTransition` to cancel the pending request and change the number.
3. The old callback can still run. `beginTransitionedRecording` checks the pending state and request number, then returns `Cancelled` without starting a recording.

This is the same idea as `m_captureGeneration` for screenshots. [TestRecordingV2.cpp](../tests/TestRecordingV2.cpp) deliberately calls the old callback after stopping. That makes the timing reproducible without having to hit a keyboard shortcut at just the right moment.

### Where do frames go when the writer falls behind?

Open [GifRecorder.cpp](../src/record/GifRecorder.cpp). The file still bears the GIF name, but MP4 and animated WebP pass through it too. The writer thread writes the first frame directly during initialization. For later frames, start at these four points.

| Find | What to watch for |
| --- | --- |
| `onFrame` | If there's room, it pushes the image and timestamp into `m_frameQueue` and wakes the writer thread. If the queue is full, it drops the incoming frame. |
| `m_writerCv.wait` | The writer waits for a frame, a stop request, or an abort. It takes the front frame under the lock and encodes it once the lock goes out of scope. |
| `writeFrameAtTimeOn` | The timestamp and frame rate determine the frame index. The previous frame can fill gaps in the timeline. |
| `stop` and `onWriterFinished` | A normal stop signals the writer to drain the queue before finishing. With deferred export, the user may still need to choose a final format. |

**How many frames fit in the queue?** `beginRecording` estimates capacity using 4 bytes per pixel and a budget of roughly 48 MiB, then clamps the result to 3–12 frames. At 1920 × 1080, the queue holds 6 frames. At 3840 × 2160, the minimum of 3 frames still applies, and those frames alone take about 95 MiB. The process can therefore use well over 48 MiB.

There's another buffer that's easy to miss. Open [GifEncoder::writeFrame](../src/record/GifEncoder.cpp) and find `drainUntil(0)` inside `writeAll`. Even after a frame leaves the queue, its data can still be waiting in the `QProcess` write buffer. The loop checks `bytesToWrite()` until the pending byte count reaches zero or an error occurs. To see how the test verifies this, read [writeFrameDrainsAllPendingBytesWithoutEventLoop](../tests/tst_gifencoder.cpp).

### Check the advanced paths

```bash
cmake --build build --target TestOverlayLayers TestActionRouter TestRecordingV2 -j 4
QT_QPA_PLATFORM=offscreen ./build/tests/TestOverlayLayers \
  directConnectionRetainsSelection highDpiPreviewPreservesOnePhysicalPixelStripes
QT_QPA_PLATFORM=offscreen ./build/tests/TestActionRouter \
  recordValidatorRejectsConcurrentRequestSynchronously
QT_QPA_PLATFORM=offscreen ./build/tests/TestRecordingV2 \
  stopCancelsPendingTransitionAndCountdown
```

The first two functions come from [TestOverlayLayers.cpp](../tests/TestOverlayLayers.cpp). The first checks that the selection survives synchronous signal delivery. The second checks whether black and white stripes one physical pixel wide blur into gray at 200% scaling. Look at `drawFrozenFrame` in [OverlayPaint.cpp](../src/overlay/OverlayPaint.cpp) to see where the preview uses the original frame at physical resolution. The last two commands check the [recording acknowledgment](../tests/TestActionRouter.cpp) and [stop timing](../tests/TestRecordingV2.cpp), respectively.

## Pick a feature to change

| Question | Starting point | Related test |
| --- | --- | --- |
| Why does switching desktops change how PinPix captures the screen? | [BackendFactory::resolve](../src/backend/BackendFactory.cpp) | [resolveAllLinuxWaylandDesktops](../tests/TestPlatformBackends.cpp) |
| Can I still edit annotations after opening a screenshot in the editor and pinning it to the desktop? | [LayeredImage](../src/editor/LayeredImage.h) | [captureToEditorToPin](../tests/TestLayerWorkflow.cpp) |
| How does a scrolling capture avoid duplicate rows when I scroll back a little? | [ScrollStitcher](../src/scroll/ScrollStitcher.cpp) | [partialReturnDoesNotDuplicateRows](../tests/tst_scrollstitcher.cpp) |
| What happens to my existing API key when I import someone else's settings? | [Settings::importFromJson](../src/config/SettingsStorage.cpp) | [exportJsonExcludesApiKeyByDefault](../tests/tst_settings.cpp) |

Pick a row and read the last assertion in the test first. Change one input, write down your prediction, then look for the reason in the implementation. The [architecture guide](ARCHITECTURE.md) shows how the modules fit together. When you're ready to submit a change, see the [contributing guide](../CONTRIBUTING.md).
