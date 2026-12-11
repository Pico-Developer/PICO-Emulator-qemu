# A library that contains harware related things
# This can includes:
# - Communcation with guest
# - Information about the host
android_add_library(
  TARGET android-emu-hardware
  # SHARED # Used to test if you can compile this stand alone.
  LICENSE Apache-2.0
  SOURCE_DIR
  src
  SRC android/boot-properties.c
      android/cros.c
      android/emulation/android_pipe_host.cpp
      android/emulation/android_pipe_pingpong.c
      android/emulation/android_pipe_throttle.c
      android/emulation/android_pipe_unix.cpp
      android/emulation/android_pipe_zero.c
      android/emulation/android_qemud.cpp
      android/emulation/AndroidAsyncMessagePipe.cpp
      android/emulation/AndroidMessagePipe.cpp
      android/emulation/AndroidPipe.cpp
      android/emulation/ClipboardPipe.cpp
      android/emulation/PicoemuPipe.cpp
      android/emulation/goldfish_sync.cpp
      android/emulation/GoldfishSyncCommandQueue.cpp
      android/emulation/LogcatPipe.cpp
      android/emulation/qemud/android_qemud_client.cpp
      android/emulation/qemud/android_qemud_multiplexer.cpp
      android/emulation/qemud/android_qemud_serial.cpp
      android/emulation/qemud/android_qemud_service.cpp
      android/emulation/qemud/android_qemud_sink.cpp
      android/emulation/RefcountPipe.cpp
      android/emulation/serial_line.cpp
      android/emulation/SerialLine.cpp
      android/emulation/testing/TestVmLock.cpp
      android/emulation/VmLock.cpp
      android/hw-control.cpp
      android/hw-events.c
      android/hw-fingerprint.c
      android/hw-kmsg.c
      android/hw-qemud.cpp
  DEPS android-emu-adb-interface
       android-emu-agents
       android-emu-avd
       android-emu-base
       android-emu-base-headers
       android-emu-cmdline
       android-emu-crashreport
       android-emu-feature
       android-emu-files
       android-emu-metrics
       android-emu-sockets
       android-emu-utils
       android-hw-config
       protobuf::libprotobuf)
target_link_libraries(android-emu-hardware PUBLIC android-emu-base)
target_link_libraries(android-emu-hardware PRIVATE ${CMAKE_DL_LIBS})
target_include_directories(android-emu-hardware PRIVATE src PUBLIC include)
target_compile_options(android-emu-hardware PUBLIC -Wno-extern-c-compat)

android_add_library(
  TARGET android-emu-hardware-test
  # SHARED # Used to test if you can compile this stand alone.
  LICENSE Apache-2.0
  SOURCE_DIR test
  SRC android/emulation/testing/TestAndroidPipeDevice.cpp
  DEPS android-emu-base android-emu-base-headers android-emu-hardware)
target_include_directories(android-emu-hardware-test PRIVATE src PUBLIC include
                                                                        test)

android_add_test(
  TARGET android-emu-hardware_unittests
  SOURCE_DIR test
  SRC android/emulation/android_pipe_pingpong_unittest.cpp
      android/emulation/android_pipe_zero_unittest.cpp
      android/emulation/AndroidAsyncMessagePipe_unittest.cpp
      android/emulation/DeviceContextRunner_unittest.cpp
      android/emulation/RefcountPipe_unittest.cpp
      android/emulation/VmLock_unittest.cpp
  DEPS android-emu
       android-emu-agents
       android-emu-base
       android-emu-base-headers
       android-emu-cmdline
       android-emu-hardware
       android-emu-hardware-test
       android-emu-protos
       android-emu-test-launcher
       gmock
       gmock_main
       android-emu-crashreport
       android-emu-crashreport-consent-never
       protobuf::libprotobuf)
target_include_directories(android-emu-hardware_unittests PRIVATE src test)

target_sources(android-emu-hardware PRIVATE src/android/emulation/QnnRpcOnnxPipe.cpp)



get_filename_component(QNN_RPC_ONNX_EMU_ROOT
                       "${CMAKE_CURRENT_LIST_DIR}/../../../../../"
                       ABSOLUTE)

set(_qnnrpc_enable_ort_bundle_default ON)
set(_qnnrpc_enable_cuda_default OFF)
set(_qnnrpc_enable_dml_default OFF)
set(_qnnrpc_enable_coreml_default OFF)
if (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32 OR APPLE)
  set(_qnnrpc_enable_ort_bundle_default ON)
endif()
if (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
  set(_qnnrpc_enable_cuda_default ON)
endif()
if (WIN32)
  set(_qnnrpc_enable_dml_default ON)
endif()
if (APPLE)
  set(_qnnrpc_enable_coreml_default ON)
endif()

option(QNN_RPC_ONNX_ENABLE_ORT_BUNDLE "Bundle ONNXRuntime runtime libraries for QnnRpcOnnxPipe (runtime-only, no link-time dependency)" ${_qnnrpc_enable_ort_bundle_default})
option(QNN_RPC_ONNX_ENABLE_CUDA_ORT "Bundle CUDA ONNXRuntime runtime libraries" ${_qnnrpc_enable_cuda_default})
option(QNN_RPC_ONNX_ENABLE_DML_ORT "Bundle DirectML ONNXRuntime runtime libraries for Windows packaging" ${_qnnrpc_enable_dml_default})
option(QNN_RPC_ONNX_ENABLE_COREML_ORT "Bundle CoreML-related ONNXRuntime runtime libraries" ${_qnnrpc_enable_coreml_default})

set(QNN_RPC_ONNX_ORT_PREBUILT_ROOT
    "${QNN_RPC_ONNX_EMU_ROOT}/prebuilts/android-emulator-build/common/onnxruntime"
    CACHE PATH "Root directory containing ONNXRuntime prebuilts for different host OS/arch")

set(QNN_RPC_ONNX_ORT_CPU_PREBUILT_DIR
    ""
    CACHE PATH "Directory containing the ONNXRuntime CPU runtime library (e.g. .../onnxruntime-*/lib)")

set(QNN_RPC_ONNX_ORT_CUDA_PREBUILT_DIR
    ""
    CACHE PATH "Directory containing the ONNXRuntime CUDA runtime libraries (e.g. .../onnxruntime-*/lib)")

set(QNN_RPC_ONNX_ORT_DML_PREBUILT_DIR
    ""
    CACHE PATH "Directory containing the ONNXRuntime DirectML runtime library (e.g. .../runtimes/win-x64/native)")

set(QNN_RPC_ONNX_ORT_COREML_PREBUILT_DIR
    ""
    CACHE PATH "Directory containing the ONNXRuntime CoreML runtime libraries (e.g. .../onnxruntime-*/lib)")

set(_qnnrpc_win_cuda_default_dir "")
if (WIN32)
  set(_qnnrpc_win_cuda_prebuilt_dir "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/windows-x86_64/nvidia-cu12-runtime/bin")
  if (NOT EXISTS "${_qnnrpc_win_cuda_prebuilt_dir}")
    set(_qnnrpc_win_cuda_prebuilt_dir "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/nvidia-cu12-runtime/bin")
  endif()
  if (EXISTS "${_qnnrpc_win_cuda_prebuilt_dir}")
    set(_qnnrpc_win_cuda_default_dir "${_qnnrpc_win_cuda_prebuilt_dir}")
  endif()
endif()
set(QNN_RPC_ONNX_WIN_CUDA_DLL_DIR
    "${_qnnrpc_win_cuda_default_dir}"
    CACHE PATH "Directory containing CUDA runtime DLLs for Windows packaging")
set(QNN_RPC_ONNX_WIN_GPU_DLL_DIR
    ""
    CACHE PATH "Reserved override directory for future Windows non-CUDA GPU runtime packaging")

set(QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR
    "${CMAKE_BINARY_DIR}/lib64"
    CACHE PATH "Output directory to place bundled ONNXRuntime runtime libraries")

set(_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/onnx/cuda")
set(_QNN_RPC_ONNX_ORT_BUNDLE_DML_DIR  "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/onnx/directml")

if (QNN_RPC_ONNX_ENABLE_ORT_BUNDLE)
  set(_qnnrpc_ort_cpu_libs "")
  set(_qnnrpc_ort_cpu_dir "")
  set(_qnnrpc_ort_cuda_lib "")
  set(_qnnrpc_ort_cuda_providers_shared "")
  set(_qnnrpc_ort_cuda_providers_cuda "")
  set(_qnnrpc_ort_dml_lib "")
  set(_qnnrpc_ort_coreml_providers_shared "")
  set(_qnnrpc_ort_coreml_provider "")
  set(_qnnrpc_ort_bundle_outputs "")
  set(_qnnrpc_ort_bundle_outputs_cuda "")
  set(_qnnrpc_ort_bundle_outputs_dml  "")
  set(_qnnrpc_can_bundle TRUE)

  set(_qnnrpc_ort_cpu_search_dirs "")
  if (QNN_RPC_ONNX_ORT_CPU_PREBUILT_DIR)
    list(APPEND _qnnrpc_ort_cpu_search_dirs "${QNN_RPC_ONNX_ORT_CPU_PREBUILT_DIR}")
  endif()
  if (EXISTS "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}")
    if (APPLE)
      file(GLOB _qnnrpc_ort_root_candidates "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/onnxruntime-osx-*/lib")
    elseif(WIN32)
      file(GLOB _qnnrpc_ort_root_candidates
           "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/onnxruntime-win-*/lib")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
      file(GLOB _qnnrpc_ort_root_candidates "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/onnxruntime-linux-*/lib")
    else()
      set(_qnnrpc_ort_root_candidates "")
    endif()
    list(APPEND _qnnrpc_ort_cpu_search_dirs ${_qnnrpc_ort_root_candidates})
  endif()
  list(REMOVE_DUPLICATES _qnnrpc_ort_cpu_search_dirs)

  foreach(_d IN LISTS _qnnrpc_ort_cpu_search_dirs)
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
      file(GLOB _libs "${_d}/libonnxruntime.so*")
      list(FILTER _libs EXCLUDE REGEX "providers")
    elseif(APPLE)
      file(GLOB _libs "${_d}/libonnxruntime*.dylib")
      list(FILTER _libs EXCLUDE REGEX "providers")
    elseif(WIN32)
      file(GLOB _libs "${_d}/onnxruntime.dll")
      list(FILTER _libs EXCLUDE REGEX "providers")
    else()
      set(_libs "")
    endif()

    if (_libs)
      list(SORT _libs)
      set(_qnnrpc_ort_cpu_libs ${_libs})
      set(_qnnrpc_ort_cpu_dir "${_d}")
      break()
    endif()
  endforeach()

  if (NOT _qnnrpc_ort_cpu_libs)
    if (WIN32)
      message(STATUS
              "Standalone ONNXRuntime CPU runtime library was not found; Windows CUDA/DirectML bundles remain enabled.")
    else()
      message(WARNING
              "QNN_RPC_ONNX_ENABLE_ORT_BUNDLE=ON but ONNXRuntime CPU runtime library was not found.\n"
              "Skipping bundle copy for this build. Set -DQNN_RPC_ONNX_ORT_CPU_PREBUILT_DIR=<path-to-lib-dir> or place prebuilts under ${QNN_RPC_ONNX_ORT_PREBUILT_ROOT} to enable packaging.")
      set(_qnnrpc_can_bundle FALSE)
    endif()
  endif()

  if (QNN_RPC_ONNX_ENABLE_CUDA_ORT AND _qnnrpc_can_bundle)
    set(_qnnrpc_ort_cuda_search_dirs "")
    if (QNN_RPC_ONNX_ORT_CUDA_PREBUILT_DIR)
      list(APPEND _qnnrpc_ort_cuda_search_dirs "${QNN_RPC_ONNX_ORT_CUDA_PREBUILT_DIR}")
    endif()
    if (EXISTS "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}")
      if (WIN32)
        file(GLOB _qnnrpc_ort_cuda_candidates
             "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/windows-x86_64/onnxruntime-*/lib"
             "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/onnxruntime-win-*/lib")
      else()
        file(GLOB _qnnrpc_ort_cuda_candidates "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/onnxruntime-*/lib")
      endif()
      list(APPEND _qnnrpc_ort_cuda_search_dirs ${_qnnrpc_ort_cuda_candidates})
    endif()
    list(REMOVE_DUPLICATES _qnnrpc_ort_cuda_search_dirs)

    foreach(_d IN LISTS _qnnrpc_ort_cuda_search_dirs)
      if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
        file(GLOB _libs "${_d}/libonnxruntime.so*")
        list(FILTER _libs EXCLUDE REGEX "providers")
        if (_libs AND EXISTS "${_d}/libonnxruntime_providers_shared.so" AND EXISTS "${_d}/libonnxruntime_providers_cuda.so")
          list(SORT _libs)
          list(GET _libs 0 _qnnrpc_ort_cuda_lib)
          set(_qnnrpc_ort_cuda_providers_shared "${_d}/libonnxruntime_providers_shared.so")
          set(_qnnrpc_ort_cuda_providers_cuda "${_d}/libonnxruntime_providers_cuda.so")
          break()
        endif()
      elseif(WIN32)
        if (EXISTS "${_d}/onnxruntime.dll" AND
            EXISTS "${_d}/onnxruntime_providers_shared.dll" AND
            EXISTS "${_d}/onnxruntime_providers_cuda.dll")
          set(_qnnrpc_ort_cuda_lib "${_d}/onnxruntime.dll")
          set(_qnnrpc_ort_cuda_providers_shared "${_d}/onnxruntime_providers_shared.dll")
          set(_qnnrpc_ort_cuda_providers_cuda "${_d}/onnxruntime_providers_cuda.dll")
          break()
        endif()
      endif()
    endforeach()

    if (NOT _qnnrpc_ort_cuda_lib)
      message(WARNING
              "QNN_RPC_ONNX_ENABLE_CUDA_ORT=ON but CUDA ONNXRuntime runtime libraries were not found.\n"
              "Skipping CUDA packaging for this build. Set -DQNN_RPC_ONNX_ORT_CUDA_PREBUILT_DIR=<path-to-lib-dir> or place prebuilts under ${QNN_RPC_ONNX_ORT_PREBUILT_ROOT} to enable packaging.")
      set(QNN_RPC_ONNX_ENABLE_CUDA_ORT OFF)
    endif()
  endif()

  if (QNN_RPC_ONNX_ENABLE_DML_ORT AND _qnnrpc_can_bundle AND WIN32)
    set(_qnnrpc_ort_dml_search_dirs "")
    if (QNN_RPC_ONNX_ORT_DML_PREBUILT_DIR)
      list(APPEND _qnnrpc_ort_dml_search_dirs "${QNN_RPC_ONNX_ORT_DML_PREBUILT_DIR}")
    endif()
    if (EXISTS "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}")
      file(GLOB _qnnrpc_ort_dml_candidates
           "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/windows-x86_64/onnxruntime-directml/lib"
           "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/windows-x86_64/Microsoft.ML.OnnxRuntime.DirectML.*/runtimes/win-x64/native")
      list(APPEND _qnnrpc_ort_dml_search_dirs ${_qnnrpc_ort_dml_candidates})
    endif()
    list(REMOVE_DUPLICATES _qnnrpc_ort_dml_search_dirs)

    foreach(_d IN LISTS _qnnrpc_ort_dml_search_dirs)
      if (EXISTS "${_d}/onnxruntime.dll")
        set(_qnnrpc_ort_dml_lib "${_d}/onnxruntime.dll")
        break()
      endif()
    endforeach()

    if (NOT _qnnrpc_ort_dml_lib)
      message(WARNING
              "QNN_RPC_ONNX_ENABLE_DML_ORT=ON but DirectML ONNXRuntime runtime library was not found.\n"
              "Skipping DML packaging for this build. Set -DQNN_RPC_ONNX_ORT_DML_PREBUILT_DIR=<path-to-lib-dir> or place prebuilts under ${QNN_RPC_ONNX_ORT_PREBUILT_ROOT} to enable packaging.")
      set(QNN_RPC_ONNX_ENABLE_DML_ORT OFF)
    endif()
  endif()

  if (_qnnrpc_can_bundle)
    add_custom_target(qnn-rpc-onnx-ort-bundle ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_QNN_RPC_ONNX_ORT_BUNDLE_DML_DIR}"
        VERBATIM)
    foreach(_cpu_lib IN LISTS _qnnrpc_ort_cpu_libs)
      get_filename_component(_cpu_lib_name "${_cpu_lib}" NAME)
      add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_cpu_lib}"
                  "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/${_cpu_lib_name}"
          VERBATIM)
      list(APPEND _qnnrpc_ort_bundle_outputs "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/${_cpu_lib_name}")
    endforeach()

  if (QNN_RPC_ONNX_ENABLE_CUDA_ORT)
    if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
      get_filename_component(_qnnrpc_cuda_name "${_qnnrpc_ort_cuda_lib}" NAME)
      string(REPLACE "libonnxruntime.so" "libonnxruntime_cuda.so" _qnnrpc_cuda_out_name "${_qnnrpc_cuda_name}")
      add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_qnnrpc_ort_cuda_lib}"
                  "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/${_qnnrpc_cuda_out_name}"
          COMMAND ${CMAKE_COMMAND} -E rm -f "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_cuda.so"
          COMMAND ${CMAKE_COMMAND} -E create_symlink
                  "${_qnnrpc_cuda_out_name}"
                  "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_cuda.so"
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_qnnrpc_ort_cuda_providers_shared}"
                  "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_shared.so"
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_qnnrpc_ort_cuda_providers_cuda}"
                  "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_cuda.so"
          VERBATIM)
      list(APPEND _qnnrpc_ort_bundle_outputs
           "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/${_qnnrpc_cuda_out_name}"
           "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_shared.so"
           "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_cuda.so")
    elseif(WIN32)
      get_filename_component(_qnnrpc_cuda_ort_name "${_qnnrpc_ort_cuda_lib}" NAME)
      get_filename_component(_qnnrpc_cuda_shared_name "${_qnnrpc_ort_cuda_providers_shared}" NAME)
      get_filename_component(_qnnrpc_cuda_provider_name "${_qnnrpc_ort_cuda_providers_cuda}" NAME)
      add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_qnnrpc_ort_cuda_lib}"
                  "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_qnnrpc_cuda_ort_name}"
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_qnnrpc_ort_cuda_providers_shared}"
                  "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_qnnrpc_cuda_shared_name}"
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
                  "${_qnnrpc_ort_cuda_providers_cuda}"
                  "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_qnnrpc_cuda_provider_name}"
          VERBATIM)
      list(APPEND _qnnrpc_ort_bundle_outputs_cuda
           "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_qnnrpc_cuda_ort_name}"
           "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_qnnrpc_cuda_shared_name}"
           "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_qnnrpc_cuda_provider_name}")
      set(_qnnrpc_win_cuda_runtime_search_dirs "")
      if (QNN_RPC_ONNX_WIN_CUDA_DLL_DIR AND EXISTS "${QNN_RPC_ONNX_WIN_CUDA_DLL_DIR}")
        list(APPEND _qnnrpc_win_cuda_runtime_search_dirs "${QNN_RPC_ONNX_WIN_CUDA_DLL_DIR}")
      endif()
      if (QNN_RPC_ONNX_WIN_GPU_DLL_DIR AND EXISTS "${QNN_RPC_ONNX_WIN_GPU_DLL_DIR}")
        list(APPEND _qnnrpc_win_cuda_runtime_search_dirs "${QNN_RPC_ONNX_WIN_GPU_DLL_DIR}")
      endif()
      if (_qnnrpc_ort_cuda_lib)
        get_filename_component(_qnnrpc_ort_cuda_lib_dir "${_qnnrpc_ort_cuda_lib}" DIRECTORY)
        list(APPEND _qnnrpc_win_cuda_runtime_search_dirs "${_qnnrpc_ort_cuda_lib_dir}")
      endif()
      if (EXISTS "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}")
        file(GLOB _qnnrpc_win_cuda_root_candidates
             "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/nvidia-*/bin"
             "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/windows-x86_64/*/bin"
             "${QNN_RPC_ONNX_ORT_PREBUILT_ROOT}/windows-x86_64/nvidia-*/bin")
        list(APPEND _qnnrpc_win_cuda_runtime_search_dirs ${_qnnrpc_win_cuda_root_candidates})
      endif()
      list(REMOVE_DUPLICATES _qnnrpc_win_cuda_runtime_search_dirs)
      set(_qnnrpc_win_cuda_runtime_dlls "")
      foreach(_qnnrpc_cuda_dir IN LISTS _qnnrpc_win_cuda_runtime_search_dirs)
        if (NOT EXISTS "${_qnnrpc_cuda_dir}")
          continue()
        endif()
        file(GLOB _qnnrpc_cuda_dir_dlls
             "${_qnnrpc_cuda_dir}/cudart64*.dll"
             "${_qnnrpc_cuda_dir}/cublas64*.dll"
             "${_qnnrpc_cuda_dir}/cublasLt64*.dll"
             "${_qnnrpc_cuda_dir}/cufft64*.dll"
             "${_qnnrpc_cuda_dir}/curand64*.dll"
             "${_qnnrpc_cuda_dir}/cudnn*.dll"
             "${_qnnrpc_cuda_dir}/nvrtc64*.dll"
             "${_qnnrpc_cuda_dir}/nvJitLink*.dll"
             "${_qnnrpc_cuda_dir}/nvjitlink*.dll")
        list(APPEND _qnnrpc_win_cuda_runtime_dlls ${_qnnrpc_cuda_dir_dlls})
      endforeach()
      list(REMOVE_DUPLICATES _qnnrpc_win_cuda_runtime_dlls)
      foreach(_dll IN LISTS _qnnrpc_win_cuda_runtime_dlls)
        get_filename_component(_dll_name "${_dll}" NAME)
        add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_dll}"
                    "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_dll_name}"
            VERBATIM)
        list(APPEND _qnnrpc_ort_bundle_outputs_cuda
             "${_QNN_RPC_ONNX_ORT_BUNDLE_CUDA_DIR}/${_dll_name}")
      endforeach()
    endif()
  endif()

  if (QNN_RPC_ONNX_ENABLE_DML_ORT AND WIN32)
    get_filename_component(_qnnrpc_dml_ort_name "${_qnnrpc_ort_dml_lib}" NAME)
    add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_qnnrpc_ort_dml_lib}"
                "${_QNN_RPC_ONNX_ORT_BUNDLE_DML_DIR}/${_qnnrpc_dml_ort_name}"
        VERBATIM)
    list(APPEND _qnnrpc_ort_bundle_outputs_dml
         "${_QNN_RPC_ONNX_ORT_BUNDLE_DML_DIR}/${_qnnrpc_dml_ort_name}")
  endif()

  if (QNN_RPC_ONNX_ENABLE_COREML_ORT)
    set(_qnnrpc_ort_coreml_search_dirs "")
    if (QNN_RPC_ONNX_ORT_COREML_PREBUILT_DIR)
      list(APPEND _qnnrpc_ort_coreml_search_dirs "${QNN_RPC_ONNX_ORT_COREML_PREBUILT_DIR}")
    endif()
    list(APPEND _qnnrpc_ort_coreml_search_dirs ${_qnnrpc_ort_cpu_search_dirs})
    list(REMOVE_DUPLICATES _qnnrpc_ort_coreml_search_dirs)

    foreach(_d IN LISTS _qnnrpc_ort_coreml_search_dirs)
      if (APPLE)
        if (EXISTS "${_d}/libonnxruntime_providers_shared.dylib")
          set(_qnnrpc_ort_coreml_providers_shared "${_d}/libonnxruntime_providers_shared.dylib")
        endif()
        if (EXISTS "${_d}/libonnxruntime_providers_coreml.dylib")
          set(_qnnrpc_ort_coreml_provider "${_d}/libonnxruntime_providers_coreml.dylib")
        endif()
      endif()
      if (_qnnrpc_ort_coreml_provider OR _qnnrpc_ort_coreml_providers_shared) 
        break()
      endif()
    endforeach()

    if (APPLE)
      if (_qnnrpc_ort_coreml_providers_shared)
        add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_qnnrpc_ort_coreml_providers_shared}"
                    "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_shared.dylib"
            VERBATIM)
        list(APPEND _qnnrpc_ort_bundle_outputs "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_shared.dylib")
      endif()
      if (_qnnrpc_ort_coreml_provider)
        add_custom_command(TARGET qnn-rpc-onnx-ort-bundle POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_qnnrpc_ort_coreml_provider}"
                    "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_coreml.dylib"
            VERBATIM)
        list(APPEND _qnnrpc_ort_bundle_outputs "${QNN_RPC_ONNX_ORT_BUNDLE_OUT_DIR}/libonnxruntime_providers_coreml.dylib")
      endif()
    endif()
  endif()

    add_dependencies(android-emu-hardware qnn-rpc-onnx-ort-bundle)
    list(REMOVE_DUPLICATES _qnnrpc_ort_bundle_outputs)
    list(REMOVE_DUPLICATES _qnnrpc_ort_bundle_outputs_cuda)
    list(REMOVE_DUPLICATES _qnnrpc_ort_bundle_outputs_dml)
    if (_qnnrpc_ort_bundle_outputs)
      install(FILES ${_qnnrpc_ort_bundle_outputs} DESTINATION lib64 OPTIONAL)
    endif()
    if (_qnnrpc_ort_bundle_outputs_cuda)
      install(FILES ${_qnnrpc_ort_bundle_outputs_cuda} DESTINATION lib64/onnx/cuda OPTIONAL)
    endif()
    if (_qnnrpc_ort_bundle_outputs_dml)
      install(FILES ${_qnnrpc_ort_bundle_outputs_dml} DESTINATION lib64/onnx/directml OPTIONAL)
    endif()
  endif()
endif()
