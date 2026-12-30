find_package(Qt6 REQUIRED COMPONENTS Test)

set(PINPIX_TESTS
    TestActionRouter
    TestAnnotationInteraction
    TestAnnotationToolsV2
    TestCaptureModes
    TestPinSuiteV2
    TestAutomationAndScripts
    TestScrollAndStitch
    TestScrollTiming
    TestOcrStructuredTranslate
    TestRecordingV2
    TestLayerModel
    TestPinMedia
    TestPinCard
    TestPinPayload
    TestAnimatedPin
    TestLiveWindowFeed
    TestResidentPins
    TestLayerWorkflow
    TestPinEditing
    TestPinView
    TestOverlayLayers
    TestOverlaySelection
    TestSmartSelection
    TestLayerCanvas
    TestLayerEditor
    TestVisualRegions
    TestAccessibleRegions
    TestPinSession
    TestPinTools
    TestProjectFile
    TestFrameBounds
    TestImagePrint
    TestQrReader
    tst_screenmapper
    tst_selection
    tst_settings
    tst_annotation
    tst_settingsdialog
    tst_tray
    tst_gifencoder
    tst_gifrecorder
    tst_scrollstitcher
    tst_ocrengine
    tst_application
    tst_theme
    tst_desktopservices
    tst_i18n
    TestPinGestures
    TestCaptureHistory
    TestPinContent
    TestPinText
    TestOfflineAiEngines
)

find_program(DBUS_RUN_SESSION dbus-run-session)
if(DBUS_RUN_SESSION)
    list(APPEND PINPIX_TESTS tst_screenshot2 TestPlatformBackends)
endif()
if(XCB_FOUND)
    list(APPEND PINPIX_TESTS tst_ewmh)
endif()

foreach(test_name ${PINPIX_TESTS})
    add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE pinpix_core Qt6::Test)
    if(test_name STREQUAL "tst_screenshot2" OR test_name STREQUAL "TestPlatformBackends")
        add_test(NAME ${test_name} COMMAND ${DBUS_RUN_SESSION} -- $<TARGET_FILE:${test_name}>)
    else()
        add_test(NAME ${test_name} COMMAND ${test_name})
    endif()
endforeach()

# Run QWidget-based tests headless under the Qt offscreen platform plugin.
set_tests_properties(
    TestAnnotationInteraction
    TestAnnotationToolsV2
    TestCaptureModes
    TestPinSuiteV2
    TestAutomationAndScripts
    TestScrollAndStitch
    TestScrollTiming
    TestOcrStructuredTranslate
    TestRecordingV2
    TestLayerModel
    TestPinMedia
    TestPinCard
    TestPinPayload
    TestAnimatedPin
    TestLiveWindowFeed
    TestResidentPins
    TestLayerWorkflow
    TestPinEditing
    TestPinView
    TestOverlayLayers
    TestOverlaySelection
    TestSmartSelection
    TestLayerCanvas
    TestLayerEditor
    TestPinTools
    TestImagePrint
    TestQrReader
    tst_annotation
    tst_settingsdialog
    tst_tray
    tst_scrollstitcher
    tst_ocrengine
    tst_theme
    tst_i18n
    TestPinGestures
    TestCaptureHistory
    TestPinContent
    TestPinText
    TestOfflineAiEngines
    PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)
set_tests_properties(tst_application PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PINPIX_RECORD_POLLING=1;PINPIX_NO_FIRST_RUN_ASK=1"
)
if(DBUS_RUN_SESSION)
    set_tests_properties(tst_screenshot2 TestPlatformBackends PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
endif()

target_compile_definitions(tst_application PRIVATE PINPIX_BINARY="$<TARGET_FILE:pinpix>")
add_dependencies(tst_application pinpix)

# Test the embedded KWin script under Node's built-in VM when available.
find_program(PINPIX_NODE_EXECUTABLE NAMES node nodejs)
if(PINPIX_NODE_EXECUTABLE)
    add_test(NAME tst_kwinscript COMMAND ${PINPIX_NODE_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tst_kwinscript.js
             ${CMAKE_SOURCE_DIR}/resources/pinpix-kwin.js)
endif()
