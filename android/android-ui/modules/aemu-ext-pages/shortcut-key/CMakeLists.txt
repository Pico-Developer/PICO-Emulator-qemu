android_qt_lib(
  TARGET ext-page-shortcut-key
  INCLUDES src
  SRC android/skin/qt/extended-pages/shortcut-key-page.cpp
      android/skin/qt/extended-pages/shortcut-key-page.ui
  DEPS aemu-ui-qt-base
       android-emu
       qemu-host-common-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Widgets
       ui::gl-qt-bridge
       ui::widgets)
