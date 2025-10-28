android_qt_lib(
  TARGET ext-page-about-simulator
  INCLUDES src
  SRC android/skin/qt/extended-pages/about-simulator-page.cpp
      android/skin/qt/extended-pages/about-simulator-page.ui
  DEPS aemu-ui-qt-base
       android-emu
       qemu-host-common-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Widgets
       ui::gl-qt-bridge
       ui::widgets)
