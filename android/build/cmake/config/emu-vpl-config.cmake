# Copyright (c) 2024 ByteDance Ltd. Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License"); you may not use this file except in compliance with
# the License. You may obtain a copy of the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the License for the
# specific language governing permissions and limitations under the License.

get_filename_component(
  PREBUILT_ROOT
  "${ANDROID_QEMU2_TOP_DIR}/../../prebuilts/android-emulator-build/common/libvpl/${ANDROID_TARGET_TAG}"
  ABSOLUTE)

set(VPL_INCLUDE_DIR "${PREBUILT_ROOT}/include/")
set(VPL_INCLUDE_DIRS "${VPL_INCLUDE_DIR}")
set(VPL_LIBRARIES "${PREBUILT_ROOT}/lib/libvpl${CMAKE_STATIC_LIBRARY_SUFFIX}")
set(VPL_FOUND TRUE)

android_add_prebuilt_library(
  PACKAGE VPL
  MODULE VPL LOCATION "${PREBUILT_ROOT}/lib/libvpl"
  INCLUDES "${PREBUILT_ROOT}/include"
  LIBNAME libvpl
  URL "https://github.com/intel/libvpl/releases/tag/v2.14.0/"
  LICENSE "MIT license"
  NOTICE "https://github.com/intel/libvpl/blob/main/README.md"
  LOCAL "${ANDROID_QEMU2_TOP_DIR}/LICENSES/LICENSE.VPL")

set(PACKAGE_EXPORT
    "VPL_INCLUDE_DIR;VPL_INCLUDE_DIRS;VPL_LIBRARIES;VPL_FOUND")
