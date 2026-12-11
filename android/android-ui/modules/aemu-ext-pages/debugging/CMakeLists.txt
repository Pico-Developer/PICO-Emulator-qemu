android_qt_lib(
  TARGET ext-page-debugging
  INCLUDES src
  SRC android/skin/qt/extended-pages/debugging-page.cpp
      android/skin/qt/extended-pages/debugging-page.ui
      android/skin/qt/extended-pages/circle-tick-slider.cpp
  DEPS aemu-ui-qt-base
       android-emu
       qemu-host-common-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Widgets
       ui::gl-qt-bridge
       ui::widgets)
