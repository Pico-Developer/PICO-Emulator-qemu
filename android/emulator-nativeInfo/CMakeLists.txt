android_add_executable(
  TARGET emulator-nativeInfo INSTALL .
  LICENSE Apache-2.0
  SRC # cmake-format: sortable
      main-emulator-nativeInfo.cpp
      PlatformInfo.cpp
      OpenglInfo.cpp
      VulkanInfo.cpp
      MockAndroidMultiDisplayAgent.cpp
      MockAndroidEmulatorWindowAgent.cpp
      IPInfo.cpp
      JsonOperation.cpp
  DEPS curl
  android-emu
  android-emu-base-headers
  gfxstream_backend_static
  nlohmann_json::nlohmann_json)

android_target_compile_options(emulator-nativeInfo Clang
                               PRIVATE "-Wno-invalid-constexpr")

target_compile_options(emulator-nativeInfo PRIVATE -DGFXSTREAM_ENABLE_HOST_GLES=1)

android_target_compile_definitions(emulator-nativeInfo windows
                               PRIVATE -DVK_USE_PLATFORM_WIN32_KHR)
android_target_dependency(emulator-nativeInfo all RUNTIME_OS_DEPENDENCIES)
android_target_properties(emulator-nativeInfo all "${RUNTIME_OS_PROPERTIES}")

android_target_link_libraries(emulator-nativeInfo linux-x86_64 PRIVATE -lX11)

if(WINDOWS)
    set(EVENTTRACKER_LAUNCHER ${AOSP_ROOT}/external/qemu/android/emulator-nativeInfo/emulator-nativeInfo-launcher.bat>emulator-nativeInfo-launcher.bat)
else()
    set(EVENTTRACKER_LAUNCHER ${AOSP_ROOT}/external/qemu/android/emulator-nativeInfo/emulator-nativeInfo-launcher.sh>emulator-nativeInfo-launcher.sh)
endif()

android_license(TARGET "NATIVEINFO_LAUNCHER" LIBNAME None SPDX None LICENSE None LOCAL None)
android_target_dependency(emulator-nativeInfo all NATIVEINFO_LAUNCHER)


if(WINDOWS)
    install(FILES emulator-nativeInfo-launcher.bat DESTINATION .)
else()
    install(FILES emulator-nativeInfo-launcher.sh PERMISSIONS OWNER_EXECUTE OWNER_WRITE OWNER_READ DESTINATION .)
endif()
