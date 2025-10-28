android_add_library(
  SHARED 1
  TARGET stacktracer
  LIBNAME
    stacktracer
  URL
    ""
  REPO "${ANDROID_QEMU2_TOP_DIR}"
  LICENSE "${ANDROID_QEMU2_TOP_DIR}/LICENSES/LICENSE.APACHE2"
  LICENSE "APACHE2"
  SRC stacktracer.cc)
target_include_directories(stacktracer PRIVATE ${ANDROID_QEMU2_TOP_DIR})
android_install_shared_library(TARGET stacktracer)
