android_add_library(
  TARGET android-emu-utils
  # SHARED Used to test if you can compile this stand alone.
  LICENSE Apache-2.0
  SOURCE_DIR
  src
  SRC android/emulation/ParameterList.cpp
      android/skin/rect.c
      android/utils/assert.c
      android/utils/async.cpp
      android/utils/cbuffer.c
      android/utils/dns.cpp
      android/utils/exec.cpp
      android/utils/format.cpp
      android/utils/host_bitness.cpp
      android/utils/http_utils.cpp
      android/utils/intmap.c
      android/utils/iolooper.cpp
      android/utils/ipaddr.cpp
      android/utils/lineinput.c
      android/utils/lock.cpp
      android/utils/Random.cpp
      android/utils/reflist.c
      android/utils/refset.c
      android/utils/system_wrapper.cpp
      android/utils/timezone.cpp
      android/utils/uri.cpp
      android/utils/utf8_utils.cpp
      android/utils/vector.c
  DEPS android-emu-base android-emu-base-headers)
target_include_directories(android-emu-utils PRIVATE src PUBLIC include)
string(REPLACE "\\" "\\\\" AEMU_BUILD_INFO_PRODUCT_COMPONENT
               "${OPTION_PRODUCT_COMPONENT}")
string(REPLACE "\"" "\\\"" AEMU_BUILD_INFO_PRODUCT_COMPONENT
               "${AEMU_BUILD_INFO_PRODUCT_COMPONENT}")
string(REPLACE "\\" "\\\\" AEMU_BUILD_INFO_PDM_BUILD_NUMBER
               "${OPTION_PDM_BUILD_NUMBER}")
string(REPLACE "\"" "\\\"" AEMU_BUILD_INFO_PDM_BUILD_NUMBER
               "${AEMU_BUILD_INFO_PDM_BUILD_NUMBER}")
target_compile_definitions(
  android-emu-utils
  # Keep build metadata alongside version macros so downstream code sees a
  # single source of truth for build-time strings.
  PUBLIC "ANDROID_SDK_TOOLS_REVISION=${OPTION_SDK_TOOLS_REVISION}"
         "ANDROID_SDK_TOOLS_BUILD_NUMBER=${OPTION_SDK_TOOLS_BUILD_NUMBER}"
         "EMULATOR_VERSION_IS_RELEASE_PATCH=${OPTION_VERSION_IS_RELEASE_PATCH}"
         "AEMU_BUILD_INFO_PRODUCT_COMPONENT=\"${AEMU_BUILD_INFO_PRODUCT_COMPONENT}\""
         "AEMU_BUILD_INFO_PDM_BUILD_NUMBER=\"${AEMU_BUILD_INFO_PDM_BUILD_NUMBER}\"")
if(WINDOWS_MSVC_X86_64)
  target_link_libraries(android-emu-utils PRIVATE ws2_32::ws2_32
                                                  iphlpapi::iphlpapi)
endif()

android_add_test(
  TARGET android-emu-utils_unittests
  SOURCE_DIR test
  SRC android/skin/rect_unittest.cpp
      android/utils/dns_unittest.cpp
      android/utils/format_unittest.cpp
      android/utils/host_bitness_unittest.cpp
      android/utils/path_unittest.cpp
      android/utils/Random_unittest.cpp
      android/utils/sockets_unittest.cpp
  WINDOWS android/utils/win32_cmdline_quote_unittest.cpp
  DEPS android-emu-base android-emu-base-headers android-emu-utils gtest
       gtest_main)
target_include_directories(android-emu-utils_unittests PRIVATE src)
target_compile_options(android-emu-utils_unittests PRIVATE -Wno-extern-c-compat)
