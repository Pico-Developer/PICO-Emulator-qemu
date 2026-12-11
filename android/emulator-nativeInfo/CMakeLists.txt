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

target_compile_definitions(emulator-nativeInfo PRIVATE
                           VK_BASE_VERSION_1_0
                           VK_BASE_VERSION_1_1
                           VK_BASE_VERSION_1_2
                           VK_BASE_VERSION_1_3
                           VK_BASE_VERSION_1_4
                           VK_COMPUTE_VERSION_1_0
                           VK_COMPUTE_VERSION_1_1
                           VK_COMPUTE_VERSION_1_2
                           VK_COMPUTE_VERSION_1_3
                           VK_COMPUTE_VERSION_1_4
                           VK_GRAPHICS_VERSION_1_0
                           VK_GRAPHICS_VERSION_1_1
                           VK_GRAPHICS_VERSION_1_2
                           VK_GRAPHICS_VERSION_1_3
                           VK_GRAPHICS_VERSION_1_4
                           VK_GFXSTREAM_STRUCTURE_TYPE_EXT
                           VK_GOOGLE_gfxstream)

android_target_compile_definitions(emulator-nativeInfo windows
                               PRIVATE -DVK_USE_PLATFORM_WIN32_KHR)
android_target_compile_definitions(emulator-nativeInfo darwin-aarch64
                               PRIVATE -DVK_USE_PLATFORM_MACOS_MVK
                                       -DVK_USE_PLATFORM_METAL_EXT)
android_target_compile_definitions(emulator-nativeInfo darwin-x86_64
                               PRIVATE -DVK_USE_PLATFORM_MACOS_MVK
                                       -DVK_USE_PLATFORM_METAL_EXT)
android_target_compile_definitions(emulator-nativeInfo linux-x86_64
                               PRIVATE -DVK_USE_PLATFORM_XCB_KHR)
android_target_compile_definitions(emulator-nativeInfo linux-aarch64
                               PRIVATE -DVK_USE_PLATFORM_XCB_KHR)
android_target_dependency(emulator-nativeInfo all RUNTIME_OS_DEPENDENCIES)
android_target_properties(emulator-nativeInfo all "${RUNTIME_OS_PROPERTIES}")

android_target_link_libraries(emulator-nativeInfo linux-x86_64 PRIVATE -lX11)

if(WINDOWS)
    install(
      FILES $<TARGET_FILE:emugl_common>
            $<TARGET_FILE:android-emu-tracing>
            ${ANDROID_QEMU2_TOP_DIR}/../../prebuilts/android-emulator-build/common/libnvidia/${ANDROID_TARGET_OS_FLAVOR}-${ANDROID_TARGET_ARCH}/dll/nvml${CMAKE_SHARED_LIBRARY_SUFFIX}
      DESTINATION .)
endif()
