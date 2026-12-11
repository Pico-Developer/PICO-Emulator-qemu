set_source_files_properties(
  src/android/skin/qt/TinyExr.cpp PROPERTIES COMPILE_OPTIONS "-w")

android_qt_lib(
  TARGET aemu-ui-qt-base
  ALIAS emulator-libui LICENSE Apache-2.0
  INCLUDES
  src
  SRC android/skin/EmulatorSkin.cpp android/skin/qt/QtLogger.cpp
      android/skin/qt/QtLooper.cpp android/skin/qt/QtLooperImpl.h
  DEPS android-emu-agents
       android-emu-avd
       android-emu-base
       android-emu-base-headers
       android-emu-crashreport
       android-emu-files
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Gui
       Qt${QT_VERSION_MAJOR}::Svg
       ui::widgets)

android_add_library(
  TARGET aemu-test-server-protocol
  LICENSE Apache-2.0
  SOURCE_DIR src
  SRC android/skin/qt/emulator-test-server-protocol.cpp
  DEPS Qt${QT_VERSION_MAJOR}::Core)
target_include_directories(aemu-test-server-protocol PUBLIC src)

android_add_test(
  TARGET aemu-test-server-protocol_unittests
  SOURCE_DIR test
  SRC android/skin/qt/emulator-test-server-protocol_unittest.cpp
  DEPS aemu-test-server-protocol gmock_main Qt${QT_VERSION_MAJOR}::Core)

android_qt_lib(
  TARGET aemu-ui-qt
  ALIAS emulator-libui LICENSE Apache-2.0
  SRC android/skin/LibuiAgent.cpp
      android/skin/qt/emulator-container.cpp
      android/skin/qt/emulator-overlay.cpp
      android/skin/qt/emulator-qt-window.cpp
      android/skin/qt/event-qt.cpp
      android/skin/qt/extended-window-grpc.cpp
      android/skin/qt/extended-window-grpc.ui
      android/skin/qt/extended-window.cpp
      android/skin/qt/extended.ui
      android/skin/qt/FramelessDetector.cpp
      android/skin/qt/host-idle-inhibitor.cpp
      android/skin/qt/init-qt.cpp
      android/skin/qt/ModalOverlay.cpp
      android/skin/qt/SpinnerOverlay.cpp
      android/skin/qt/screen-off-mask-overlay.cpp
      android/skin/qt/mouse-event-handler.cpp
      android/skin/qt/multi-display-widget.cpp
      android/skin/qt/native-event-filter-factory.cpp
      android/skin/qt/native-keyboard-event-handler.cpp
      android/skin/qt/OverlayMessageCenter.cpp
      android/skin/qt/posture-selection-dialog.cpp
      android/skin/qt/postureselectiondialog.ui
      android/skin/qt/qt-keycode.cpp
      android/skin/qt/resizable-dialog.cpp
      android/skin/qt/resizable-dialog.ui
      android/skin/qt/resources.qrc
      android/skin/qt/recording-crop-overlay.cpp
      android/skin/qt/screen-mask.cpp
      android/skin/qt/static_resources.qrc
      android/skin/qt/stylesheet.cpp
      android/skin/qt/surface-qt.cpp
      android/skin/qt/tool-window.cpp
      android/skin/qt/tools.ui
      android/skin/qt/virtualscene-control-window.cpp
      android/skin/qt/virtualscene-controls.ui
      android/skin/qt/virtualscene-info-dialog.ui
      android/skin/qt/VirtualSceneInfoDialog.cpp
      android/skin/qt/winsys-qt.cpp
      android/skin/qt/xr-environment-mode-dialog.cpp
      android/skin/qt/xr-environment-mode-dialog.ui
      android/skin/qt/xr-input-mode-dialog.cpp
      android/skin/qt/xr-input-mode-dialog.ui
      android/window-agent-impl.cpp
      android/skin/qt/left-tool-window.cpp
      android/skin/qt/left-tool-window.ui
      android/skin/qt/bottom-tool-window.cpp
      android/skin/qt/bottom-tool-window.ui
      android/skin/qt/pico-controller-simulator.cpp
      android/skin/qt/pico-extended-window.cpp
      android/skin/qt/pico-extended-window.ui
      android/skin/qt/pico-eyehand-simulator.cpp
      android/skin/qt/pico-hmd-simulator.cpp
      android/skin/qt/pico-emulator-overlay.cpp
      android/skin/qt/pico-ui-command-handle.cpp
      android/skin/qt/scene-data-manager.cpp
      android/skin/qt/screenshot-manager.cpp
      android/skin/qt/screenshot-window.cpp
      android/skin/qt/HdrSkyboxImage.cpp
      android/skin/qt/TinyExr.cpp
      android/skin/qt/SceneContainer.cpp
      android/skin/qt/SceneContainer.ui
      android/skin/qt/emulator-test-server.cpp
      android/skin/qt/hand-input/hand-request-handler.cpp
      android/skin/qt/emulator-test-server-utils.cpp
      android/skin/qt/hand-input/synthetic-hand-input.cpp
      android/skin/qt/hand-input/synthetic-hand-pose.cpp
      android/skin/qt/hand-input/synthetic-hand-actions.cpp
      DEPS aemu-test-server-protocol
       aemu-ui-car-property-utils
       aemu-ui-headless
       aemu-ui-qt-base
       aemu::recording
       android-emu
       android-emu-base
       android-emu-check-impl
       android-emu-curl
       android-emu-location
       android-emu-protobuf
       android-hw-config
       ext-page-battery
       ext-page-battery-grpc
       ext-page-bugreport
       ext-page-bugreport-grpc
       ext-page-camera
       ext-page-camera-grpc
       ext-page-car
       ext-page-cellular
       ext-page-cellular-grpc
       ext-page-display
       ext-page-display-grpc
       ext-page-dpad
       ext-page-finger
       ext-page-finger-grpc
       ext-page-google-play
       ext-page-help
       ext-page-location-ui
       ext-page-microphone
       ext-page-recording
       ext-page-rotary
       ext-page-sensor-replay
       ext-page-settings
       ext-page-snapshot
       ext-page-snapshot-grpc
       ext-page-telephony
       ext-page-telephony-grpc
       ext-page-tv-remote
       ext-page-controller-setting
       ext-page-about-simulator
       ext-page-shortcut-key
       ext-page-debugging
       ext-page-experimental
       ext-page-advanced-settings
       gfxstream_stb
       protobuf::libprotobuf
       qemu-host-common-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Gui
       Qt${QT_VERSION_MAJOR}::Svg
       Qt${QT_VERSION_MAJOR}::Network
       ui::common
       ui::gl-qt-bridge
       ui::widgets
       webrtc-yuv
       zlib)

android_license(
  TARGET aemu-ui-qt
  LIBNAME tinyexr
  URL "https://github.com/ARM-software/astc-encoder/blob/3103c70ccf6194e3796467c466f5adb047deac7f/Source/tinyexr.h"
  SPDX "BSD-3-Clause AND Unlicense"
  LICENSE "https://github.com/ARM-software/astc-encoder/blob/3103c70ccf6194e3796467c466f5adb047deac7f/Source/tinyexr.h"
  LOCAL "${ANDROID_QEMU2_TOP_DIR}/LICENSES/LICENSE.TINYEXR")

android_license(
  TARGET gfxstream_stb
  LIBNAME stb
  URL "https://github.com/nothings/stb/tree/af1a5bc352164740c1cc1354942b1c6b72eacb8a"
  SPDX "Unlicense"
  LICENSE "https://github.com/nothings/stb/blob/af1a5bc352164740c1cc1354942b1c6b72eacb8a/LICENSE"
  LOCAL "${ANDROID_QEMU2_TOP_DIR}/../../hardware/google/gfxstream/third_party/stb/include/stb/LICENSE")

if(DARWIN_X86_64 OR DARWIN_AARCH64)
  target_sources(aemu-ui-qt
                 PRIVATE src/android/skin/qt/mac-native-event-filter.mm
                         src/android/skin/qt/mac-system-event-observer.mm
                         src/android/skin/qt/MacTitlebarHelper.mm)

  target_link_libraries(aemu-ui-qt PRIVATE "-framework Carbon"
                                             "-framework Accelerate"
                                             "-framework IOKit"
                                             "-framework CoreFoundation")
endif()

# Bundle handtracking runtime assets next to the built binary
if(OPTION_HANDTRACKING)
    set(HANDTRACKING_RUNTIME_DIR
        ${CMAKE_CURRENT_SOURCE_DIR}/src/android/skin/qt/handtracking)
    set(HANDTRACKING_MEDIAPIPE_ROOT
        ${ANDROID_QEMU2_TOP_DIR}/../../prebuilts/android-emulator-build/common/handtracking/mediapipe)
    set(HANDTRACKING_MEDIAPIPE_TASK
        ${HANDTRACKING_MEDIAPIPE_ROOT}/hand_landmarker.task)
    set(HANDTRACKING_WINDOWS_ONNX_MODELS
        ${HANDTRACKING_MEDIAPIPE_ROOT}/hand_detector.onnx
        ${HANDTRACKING_MEDIAPIPE_ROOT}/hand_landmarks_detector.onnx)
    set(HANDTRACKING_MEDIAPIPE_INCLUDE_DIR
        ${HANDTRACKING_MEDIAPIPE_ROOT}/include)
    set(HANDTRACKING_WINDOWS_MEDIAPIPE_DLL
        ${HANDTRACKING_MEDIAPIPE_ROOT}/windows/libhand_landmarker.dll)
    set(HANDTRACKING_MAC_MEDIAPIPE_DYLIB
        ${HANDTRACKING_MEDIAPIPE_ROOT}/mac/libhand_landmarker.dylib)

    set(HANDTRACKING_RUNTIME_FILES
        ${HANDTRACKING_RUNTIME_DIR}/config/hand_depth_runtime.conf)

    if(EXISTS ${HANDTRACKING_MEDIAPIPE_TASK})
      list(APPEND HANDTRACKING_RUNTIME_FILES
           ${HANDTRACKING_MEDIAPIPE_TASK})
    endif()
    if((DARWIN_X86_64 OR DARWIN_AARCH64) AND EXISTS ${HANDTRACKING_MAC_MEDIAPIPE_DYLIB})
      list(APPEND HANDTRACKING_RUNTIME_FILES
           ${HANDTRACKING_MAC_MEDIAPIPE_DYLIB})
    endif()
    if(WINDOWS_MSVC_X86_64)
      if(EXISTS ${HANDTRACKING_WINDOWS_MEDIAPIPE_DLL})
        list(APPEND HANDTRACKING_RUNTIME_FILES
             ${HANDTRACKING_WINDOWS_MEDIAPIPE_DLL})
      endif()
      foreach(HANDTRACKING_WINDOWS_ONNX_MODEL
              IN LISTS HANDTRACKING_WINDOWS_ONNX_MODELS)
        if(EXISTS ${HANDTRACKING_WINDOWS_ONNX_MODEL})
          list(APPEND HANDTRACKING_RUNTIME_FILES
               ${HANDTRACKING_WINDOWS_ONNX_MODEL})
        endif()
      endforeach()
    endif()

    target_include_directories(aemu-ui-qt PRIVATE
        ${HANDTRACKING_MEDIAPIPE_INCLUDE_DIR}
    )
    target_sources(aemu-ui-qt PRIVATE
        src/android/skin/qt/pico-hand-skeleton-view.cpp
        src/android/skin/qt/handtracking/HandDebugGeometry.cpp
        src/android/skin/qt/handtracking/HandTrackingManager.cpp
        src/android/skin/qt/handtracking/HandDataProcessor.cpp
        src/android/skin/qt/handtracking/HandDepthCalculator.cpp
        src/android/skin/qt/handtracking/HandDiagnosticsConfig.cpp
        src/android/skin/qt/handtracking/HandDiagnosticsLogger.cpp
        src/android/skin/qt/handtracking/HandRuntimeConfig.cpp
        src/android/skin/qt/handtracking/PinchClassifier.cpp
        src/android/skin/qt/handtracking/image-converter/RawFrameConverter.cpp
        src/android/skin/qt/handtracking/utils/Algorithm_epnp.cpp
        src/android/skin/qt/handtracking/utils/mini_cv.cpp
        src/android/skin/qt/handtracking/utils/HandPreviewWindow.cpp
    )
    if(WINDOWS_MSVC_X86_64)
      target_sources(aemu-ui-qt PRIVATE
          src/android/skin/qt/handtracking/image-converter/LibyuvConverter.cpp
      )
      target_link_libraries(aemu-ui-qt PRIVATE webrtc-yuv)
    endif()
    if(DARWIN_X86_64 OR DARWIN_AARCH64)
      target_sources(aemu-ui-qt PRIVATE
          src/android/skin/qt/handtracking/image-converter/VImageConverter.m
      )
    endif()

    add_custom_command(TARGET aemu-ui-qt POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:aemu-ui-qt>/handtracking
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${HANDTRACKING_RUNTIME_FILES}
              $<TARGET_FILE_DIR:aemu-ui-qt>/handtracking
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/distribution/picoemulator/handtracking
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${HANDTRACKING_RUNTIME_FILES}
              ${CMAKE_BINARY_DIR}/distribution/picoemulator/handtracking
    )

    add_custom_target(handtracking_assets_dist ALL
      COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/distribution/picoemulator/handtracking
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${HANDTRACKING_RUNTIME_FILES}
              ${CMAKE_BINARY_DIR}/distribution/picoemulator/handtracking
    )
endif()

if(WINDOWS_MSVC_X86_64)
  target_sources(
    aemu-ui-qt PRIVATE src/android/skin/qt/windows-native-window.cpp
                       src/android/skin/qt/windows-native-window.h
                       src/android/skin/qt/windows-system-event-observer.cpp)
  target_link_libraries(aemu-ui-qt PUBLIC dirent-win32)
  target_link_libraries(aemu-ui-qt PRIVATE advapi32::advapi32)
  target_link_libraries(aemu-ui-qt PRIVATE powrprof::powrprof)
  target_link_libraries(aemu-ui-qt PRIVATE shlwapi::shlwapi)

  # Target specific compiler flags for windows, since we include FFMPEG C
  # sources from C++ we need to make sure this flag is set for c++ sources.
  target_compile_options(
    aemu-ui-qt PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wno-literal-suffix>")
endif()
android_target_link_libraries(aemu-ui-qt linux PRIVATE -lX11)
android_target_link_libraries(aemu-ui-qt linux-aarch64 PRIVATE -lX11 -lXau
                                                               ${QT5_LINK_PATH})

if(NOT BUILDING_FOR_AARCH64)
  target_compile_definitions(aemu-ui-qt PRIVATE USE_MMX=1)
  target_compile_options(aemu-ui-qt PRIVATE "-mmmx")
endif()

if(QT_VERSION_MAJOR EQUAL 6)
  target_link_libraries(aemu-ui-qt PRIVATE Qt${QT_VERSION_MAJOR}::SvgWidgets)
endif()

# Linux compiler settings
android_target_compile_options(
  aemu-ui-qt linux-x86_64
  PRIVATE "-Wno-reserved-user-defined-literal" "-Wno-pointer-bool-conversion"
          "-Wno-deprecated-declarations" "-Wno-inconsistent-missing-override"
          "-Wno-return-type-c-linkage" "-Wno-invalid-constexpr")

# Install handtracking runtime assets for packaging
if(OPTION_HANDTRACKING)
  include(GNUInstallDirs)
  install(FILES
    ${HANDTRACKING_RUNTIME_FILES}
    # Keep a single distribution layout under <prefix>/handtracking.
    # Avoid duplicating the same files under <prefix>/share/picoemulator/handtracking.
    DESTINATION handtracking)

  # Keep ORT dylibs in lib64 (this matches darwin toolchain rpath layout).
  if(HANDTRACKING_ORT_DYLIBS)
    install(FILES
      ${HANDTRACKING_ORT_DYLIBS}
      DESTINATION lib64)
  endif()
endif()
