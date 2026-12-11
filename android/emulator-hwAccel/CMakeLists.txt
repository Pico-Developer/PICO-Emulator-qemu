prebuilt(QT5)

android_add_executable(
  TARGET hwAccelSetup INSTALL .
  LICENSE Apache-2.0
  SRC
      accel/aehdmanager.cpp
      accel/cpu_accelerator.cpp
      accel/cpuaccelerator.cpp
      accel/hypervmanager.cpp
      accel/logger.cpp
      accel/stringformat.cpp
      accel/win32unicodestring.cpp
      accel/win32utils.cpp
      accel/x86_cpuid.cpp
      main.cpp
      mainwindow.cpp
      mainwindow.ui
      resource.qrc
  DEPS
      android-emu-base
      android-emu-base-headers
      android-emu-files
      emulator-libui
      ui::widgets
      Qt${QT_VERSION_MAJOR}::Core
      Qt${QT_VERSION_MAJOR}::Gui
      Qt${QT_VERSION_MAJOR}::Svg
      Qt${QT_VERSION_MAJOR}::Widgets)

target_include_directories(hwAccelSetup PRIVATE accel)

if(WINDOWS)
  target_link_libraries(hwAccelSetup PRIVATE advapi32::advapi32 shlwapi::shlwapi)
  set_target_properties(hwAccelSetup PROPERTIES WIN32_EXECUTABLE TRUE)
  set(HWACCEL_STANDALONE_DIR "${CMAKE_BINARY_DIR}/hwAccelTool")
  set(HWACCEL_MSVC_REDIST_DIR "${CMAKE_SOURCE_DIR}/../../prebuilts/android-emulator-build/common/msvc/2019")
  if(NOT EXISTS "${HWACCEL_MSVC_REDIST_DIR}/msvcp140.dll")
    set(HWACCEL_MSVC_REDIST_DIR "${CMAKE_SOURCE_DIR}/../../prebuilts/android-emulator-build/common/msvc/2022")
  endif()

  add_custom_command(TARGET hwAccelSetup POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${HWACCEL_STANDALONE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:hwAccelSetup>" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/aehd" "${HWACCEL_STANDALONE_DIR}/aehd"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${HWACCEL_STANDALONE_DIR}/plugins"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/lib64/qt/plugins" "${HWACCEL_STANDALONE_DIR}/plugins"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/lib64/qt/lib/Qt6CoreAndroidEmu.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/lib64/qt/lib/Qt6GuiAndroidEmu.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/lib64/qt/lib/Qt6SvgAndroidEmu.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/lib64/qt/lib/Qt6SvgWidgetsAndroidEmu.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/lib64/qt/lib/Qt6WidgetsAndroidEmu.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/concrt140.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/msvcp140.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/msvcp140_1.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/msvcp140_2.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/msvcp140_atomic_wait.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/msvcp140_codecvt_ids.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/vccorlib140.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/vcruntime140.dll" "${HWACCEL_STANDALONE_DIR}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${HWACCEL_MSVC_REDIST_DIR}/vcruntime140_1.dll" "${HWACCEL_STANDALONE_DIR}/"
  )

  install(DIRECTORY "${HWACCEL_STANDALONE_DIR}/" DESTINATION hwAccelTool)
endif()

android_target_dependency(hwAccelSetup all QT5_SHARED_DEPENDENCIES)
android_target_properties(hwAccelSetup all "${QT5_SHARED_PROPERTIES}")

android_target_dependency(hwAccelSetup all RUNTIME_OS_DEPENDENCIES)
android_target_properties(hwAccelSetup all "${RUNTIME_OS_PROPERTIES}")
