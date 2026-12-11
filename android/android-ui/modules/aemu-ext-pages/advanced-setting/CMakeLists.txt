android_qt_lib(
  TARGET ext-page-advanced-settings
  INCLUDES src
  SRC android/skin/qt/extended-pages/advanced-settings-data-manager.cpp
      android/skin/qt/extended-pages/advanced-settings-data-manager.h
      android/skin/qt/extended-pages/advanced-settings-page.cpp
      android/skin/qt/extended-pages/strict-range-int-validator.cpp
      android/skin/qt/extended-pages/advanced-settings-page.ui
  DEPS aemu-ui-qt-base
       android-emu
       qemu-host-common-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Widgets
       ui::gl-qt-bridge
       ui::widgets)
