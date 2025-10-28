prebuilt(QT5)

set(WINDOWS_ICON ../images/emulator_icon.rc)
android_add_executable(
  TARGET emulator-eventTracker INSTALL .
  LICENSE Apache-2.0
  SRC # cmake-format: sortable
      ${WINDOWS_ICON} 
      TrackerLogger.cpp
      PicoEventTracker.cpp
      main-emulator-eventTracker.cpp
  DEPS 
       android-emu-base
       android-emu-base-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Network)

target_include_directories(emulator-eventTracker PRIVATE ../..
                                               ${ANDROID_QEMU2_TOP_DIR})

android_license(TARGET Qt${QT_VERSION_MAJOR}::Core LIBNAME None SPDX None LICENSE None LOCAL None)    
android_license(TARGET Qt${QT_VERSION_MAJOR}::Network LIBNAME None SPDX None LICENSE None LOCAL None)   

if(DARWIN_X86_64 OR DARWIN_AARCH64)
    target_link_libraries(
        emulator-eventTracker PRIVATE "-framework IOKit" "-framework CoreFoundation")
endif()

android_target_compile_options(emulator-eventTracker Clang
                               PRIVATE "-Wno-invalid-constexpr")

android_target_dependency(emulator-eventTracker all QT5_SHARED_DEPENDENCIES)
android_target_properties(emulator-eventTracker all "${QT5_SHARED_PROPERTIES}")

android_target_dependency(emulator-eventTracker all RUNTIME_OS_DEPENDENCIES)
android_target_properties(emulator-eventTracker all "${RUNTIME_OS_PROPERTIES}")

android_target_link_libraries(emulator-eventTracker windows PUBLIC ws2_32::ws2_32)

android_license(TARGET "EVENTTRACKER_LAUNCHER" LIBNAME None SPDX None LICENSE None LOCAL None)
android_target_dependency(emulator-eventTracker all EVENTTRACKER_LAUNCHER)
