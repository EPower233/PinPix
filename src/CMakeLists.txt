# Core static library shared by the pinpix binary and unit tests.
set(PINPIX_CORE_SOURCES
    ai/OnnxRuntimeLoader.cpp
    ai/OnnxModelDownloader.cpp
    core/VisualRegions.cpp
    backend/AccessibleRegions.cpp
    overlay/SmartSelection.cpp
    editor/LayeredImage.cpp
    editor/ProjectFile.cpp
    editor/LayerPanel.cpp
    pin/PinTools.cpp
    pin/LiveWindowFeed.cpp
    pin/AnimatedPin.cpp
    pin/PinSession.cpp
    app/CaptureHistory.cpp
    config/CapturePreset.cpp
    ui/FloatingBall.cpp
    pin/PinContent.cpp
    ocr/PinText.cpp
    ocr/QrReader.cpp
    editor/ImagePrint.cpp
    core/CapturePostProcess.cpp
    core/SelectionModel.cpp
    geometry/ScreenMapper.cpp
    util/Clipboard.cpp
    util/DesktopServices.cpp
    util/LatexRenderer.cpp
    util/OoxmlWriter.cpp
    platform/FloatingSurface.cpp
    backend/BackendFactory.cpp
    backend/wayland/KWinBridge.cpp
    backend/wayland/PortalWaylandBackend.cpp
    backend/wayland/ScreenShot2.cpp
    backend/wayland/WaylandBackend.cpp
    backend/wayland/WlrootsBackend.cpp
    overlay/Overlay.cpp
    overlay/OverlayLoupe.cpp
    overlay/OverlayPaint.cpp
    overlay/OverlaySelection.cpp
    overlay/OverlayToolbar.cpp
    overlay/OverlayAnnotation.cpp
    i18n/I18n.cpp
    ui/Theme.cpp
    editor/Annotation.cpp
    editor/AnnotationDocument.cpp
    editor/AnnotationInteraction.cpp
    editor/ImageSmartTools.cpp
    ai/BgRemovalOnnxEngine.cpp
    ai/InpaintOnnxEngine.cpp
    editor/AnnotationRenderer.cpp
    editor/AnnotationCanvas.cpp
    editor/EditorWindow.cpp
    hotkey/GlobalShortcutsPortal.cpp
    ocr/OcrEngine.cpp
    ui/OcrWindow.cpp
    ocr/FormulaOnnxEngine.cpp
    ocr/PaddleOcrOnnxEngine.cpp
    ocr/StructuredOcr.cpp
    ui/StructuredOcrDialogs.cpp
    ui/TranslateWindow.cpp
    ui/ScriptManagerDialog.cpp
    ui/CapturePresetDialog.cpp
    ocr/Translator.cpp
    scroll/ScrollStitcher.cpp
    scroll/ScrollCapturer.cpp
    stitch/StitchWindow.cpp
    record/AudioCapturer.cpp
    record/GifEncoder.cpp
    record/GifRecorder.cpp
    record/InputHud.cpp
    ui/RecordingIndicator.cpp
    record/PortalScreencast.cpp
    record/WebcamOverlay.cpp
    config/Settings.cpp
    config/SettingsStorage.cpp
    ui/SaveExportDialog.cpp
    ui/SettingsDialog.cpp
    ui/SettingsDialogPages.cpp
    ui/SettingsDialogAiPage.cpp
    app/SelfTest.cpp
    app/ActionRouter.cpp
    app/HotkeyController.cpp
    config/ShortcutMap.cpp
    script/ScriptEngine.cpp
    pin/PinWindow.cpp
    pin/PinMenu.cpp
    pin/PinEditing.cpp
    pin/PinView.cpp
    pin/PinMedia.cpp
    pin/PinCard.cpp
    app/Tray.cpp
    app/Application.cpp
    app/ApplicationCapture.cpp
    app/DiagnosticsRunner.cpp
    app/RecognitionCoordinator.cpp
    app/RecordingController.cpp
    pin/PinManager.cpp
)

set(PINPIX_HEADERS
    ai/OnnxRuntimeLoader.h
    ai/OnnxModelDownloader.h
    core/VisualRegions.h
    backend/AccessibleRegions.h
    overlay/SmartSelection.h
    editor/LayeredImage.h
    editor/ProjectFile.h
    editor/LayerPanel.h
    pin/PinTools.h
    pin/LiveWindowFeed.h
    pin/AnimatedPin.h
    pin/PinSession.h
    pin/PinState.h
    app/CaptureHistory.h
    config/CapturePreset.h
    ui/FloatingBall.h
    pin/PinContent.h
    ocr/PinText.h
    ocr/QrReader.h
    editor/ImagePrint.h
    core/Types.h
    core/CapturePostProcess.h
    core/SelectionModel.h
    geometry/ScreenMapper.h
    util/Clipboard.h
    util/DesktopServices.h
    util/LatexRenderer.h
    util/OoxmlWriter.h
    util/Log.h
    platform/FloatingSurface.h
    backend/CaptureBackend.h
    backend/BackendFactory.h
    backend/wayland/KWinBridge.h
    backend/wayland/PortalWaylandBackend.h
    backend/wayland/ScreenShot2.h
    backend/wayland/WaylandBackend.h
    backend/wayland/WlrootsBackend.h
    overlay/Overlay.h
    overlay/OverlayLoupe.h
    overlay/OverlayStyle.h
    overlay/OverlayToolbar.h
    i18n/I18n.h
    ui/Theme.h
    editor/Annotation.h
    editor/AnnotationDocument.h
    editor/AnnotationInteraction.h
    editor/ImageSmartTools.h
    ai/BgRemovalOnnxEngine.h
    ai/InpaintOnnxEngine.h
    editor/AnnotationRenderer.h
    editor/AnnotationCanvas.h
    editor/EditorWindow.h
    hotkey/GlobalShortcutsPortal.h
    ocr/OcrEngine.h
    ui/OcrWindow.h
    ui/StructuredOcrDialogs.h
    ui/TranslateWindow.h
    ui/ScriptManagerDialog.h
    ui/CapturePresetDialog.h
    ocr/FormulaOnnxEngine.h
    ocr/PaddleOcrOnnxEngine.h
    ocr/StructuredOcr.h
    ocr/Translator.h
    scroll/ScrollStitcher.h
    scroll/ScrollCapturer.h
    stitch/StitchWindow.h
    record/AudioCapturer.h
    record/GifEncoder.h
    record/GifRecorder.h
    record/InputHud.h
    ui/RecordingIndicator.h
    record/PortalScreencast.h
    record/WebcamOverlay.h
    config/ConfigModels.h
    config/Settings.h
    ui/SaveExportDialog.h
    ui/SettingsDialog.h
    app/SelfTest.h
    app/ActionRouter.h
    app/HotkeyController.h
    config/ShortcutMap.h
    script/ScriptEngine.h
    pin/PinWindow.h
    pin/PinCard.h
    app/Tray.h
    app/Application.h
    app/DiagnosticsRunner.h
    app/RecognitionCoordinator.h
    app/RecordingController.h
    pin/PinManager.h
)

if(XCB_FOUND)
    list(APPEND PINPIX_CORE_SOURCES backend/x11/Ewmh.cpp backend/x11/X11Backend.cpp)
    list(APPEND PINPIX_HEADERS backend/x11/Ewmh.h backend/x11/X11Backend.h)
endif()

if(PIPEWIRE_FOUND)
    list(APPEND PINPIX_CORE_SOURCES record/PipeWireFrameSource.cpp)
    list(APPEND PINPIX_HEADERS record/PipeWireFrameSource.h)
else()
    # Keep PipeWireFrameSource compiled as an unavailable stub so callers
    # cleanly fall back to backend polling without spreading #ifdef guards.
    list(APPEND PINPIX_CORE_SOURCES record/PipeWireFrameSource.cpp)
    list(APPEND PINPIX_HEADERS record/PipeWireFrameSource.h)
endif()

add_library(pinpix_core STATIC ${PINPIX_CORE_SOURCES} ${PINPIX_HEADERS})
target_include_directories(pinpix_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(pinpix_core PUBLIC
    Qt6::Concurrent Qt6::PrintSupport ZXing::ZXing
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::DBus Qt6::Network
)
if(Qt6Qml_FOUND)
    target_link_libraries(pinpix_core PUBLIC Qt6::Qml)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_HAVE_QML=1)
endif()
if(ZLIB_FOUND)
    target_link_libraries(pinpix_core PUBLIC ZLIB::ZLIB)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_HAVE_ZLIB=1)
endif()
if(PINPIX_HAVE_KGLOBALACCEL)
    target_link_libraries(pinpix_core PUBLIC KF6::GlobalAccel)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_HAVE_KGLOBALACCEL=1)
endif()
if(PINPIX_HAVE_KSNI)
    target_link_libraries(pinpix_core PUBLIC KF6::StatusNotifierItem)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_HAVE_KSNI=1)
endif()
if(PINPIX_HAVE_LAYERSHELL)
    target_link_libraries(pinpix_core PUBLIC LayerShellQt::Interface)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_HAVE_LAYERSHELL=1)
endif()
if(PIPEWIRE_FOUND)
    target_link_libraries(pinpix_core PUBLIC PkgConfig::PIPEWIRE)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_HAVE_PIPEWIRE=1)
endif()

if(XCB_FOUND)
    target_link_libraries(pinpix_core PUBLIC PkgConfig::XCB)
    target_compile_definitions(pinpix_core PUBLIC PINPIX_WITH_X11=1)
endif()

# Embedded KWin helper script, application icon, and translation catalog.
qt_add_resources(pinpix_core "kwinscript"
    PREFIX "/pinpix"
    BASE "${CMAKE_SOURCE_DIR}"
    FILES "${CMAKE_SOURCE_DIR}/resources/pinpix-kwin.js"
          "${CMAKE_SOURCE_DIR}/resources/icons/pinpix.png"
          "${CMAKE_SOURCE_DIR}/resources/i18n/pinpix_zh_CN.ts"
)

add_executable(pinpix main.cpp)
target_link_libraries(pinpix PRIVATE pinpix_core)

if(PINPIX_BUILD_PROBES)
    add_executable(pinpix_readme_demo EXCLUDE_FROM_ALL ../tools/probes/readme-demo.cpp)
    target_link_libraries(pinpix_readme_demo PRIVATE pinpix_core)

    add_executable(pinpix_wayland_flows EXCLUDE_FROM_ALL ../tools/probes/wayland-flows.cpp)
    target_link_libraries(pinpix_wayland_flows PRIVATE pinpix_core Qt6::Test)
    add_executable(pinpix_pin_damage EXCLUDE_FROM_ALL ../tools/probes/pin-damage.cpp)
    target_link_libraries(pinpix_pin_damage PRIVATE pinpix_core Qt6::Test)
    add_executable(pinpix_preview EXCLUDE_FROM_ALL ../tools/probes/preview.cpp)
    target_link_libraries(pinpix_preview PRIVATE pinpix_core Qt6::Test)
    add_executable(pinpix_hover EXCLUDE_FROM_ALL ../tools/probes/hover.cpp)
    target_link_libraries(pinpix_hover PRIVATE pinpix_core Qt6::Test)
    add_executable(pinpix_interactions EXCLUDE_FROM_ALL ../tools/probes/interactions.cpp)
    target_link_libraries(pinpix_interactions PRIVATE pinpix_core Qt6::Test)
    add_executable(pinpix_visual_regions EXCLUDE_FROM_ALL ../tools/probes/visual-regions.cpp)
    target_link_libraries(pinpix_visual_regions PRIVATE pinpix_core)

    add_executable(pinpix_perf EXCLUDE_FROM_ALL ../tools/probes/perf.cpp)
    target_link_libraries(pinpix_perf PRIVATE pinpix_core)
endif()
