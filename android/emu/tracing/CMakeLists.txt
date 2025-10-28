
if(WIN32)
    set(NVML_ROOT "${ANDROID_QEMU2_TOP_DIR}/../../prebuilts/android-emulator-build/common/libnvidia/windows-x86_64")
    set(NVML_INCLUDE_DIR "${NVML_ROOT}/include")
    set(NVML_LIBRARY "${NVML_ROOT}/lib/nvml.lib")
elseif(LINUX)
    set(NVML_ROOT "${ANDROID_QEMU2_TOP_DIR}/../../prebuilts/android-emulator-build/common/libnvidia/linux-x86_64")
    set(NVML_INCLUDE_DIR "${NVML_ROOT}/include")
    set(NVML_LIBRARY "${NVML_ROOT}/lib/libnvidia-ml.so")
endif()
android_add_library(TARGET android-emu-tracing SHARED LICENSE Apache-2.0
                    SRC android/base/Tracing.cpp android/base/gtop.cpp
                    DEPS android-emu-base-headers)
android_install_shared_library(TARGET android-emu-tracing)

if(WINDOWS_MSVC_X86_64)
  target_compile_definitions(android-emu-tracing PUBLIC AEMU_TRACING_SHARED
                                                 PRIVATE TRACING_EXPORTS)
endif()

target_link_libraries(android-emu-tracing PRIVATE perfetto-tracing-only protobuf::libprotobuf)
target_include_directories(android-emu-tracing PUBLIC .)

if(WIN32)
target_link_libraries(android-emu-tracing PRIVATE Pdh)
android_license(TARGET "Pdh" LIBNAME None SPDX None LICENSE None LOCAL None)
endif()

# ---------------------- NVML Configuring Start ----------------------

target_compile_definitions(android-emu-tracing PRIVATE TRACING_EXPORTS)

target_include_directories(android-emu-tracing PRIVATE ${NVML_INCLUDE_DIR})

target_link_libraries(android-emu-tracing PRIVATE ${NVML_LIBRARY})

if(WIN32)
    android_license(TARGET "${NVML_ROOT}/lib/nvml.lib" LIBNAME None SPDX None LICENSE None LOCAL None)
elseif(LINUX)
    android_license(TARGET "${NVML_ROOT}/lib/libnvidia-ml.so" LIBNAME None SPDX None LICENSE None LOCAL None)
endif()

# ---------------------- NVML Configuring End ----------------------