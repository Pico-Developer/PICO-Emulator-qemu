android_qt_lib(
  TARGET ext-page-controller-setting
  INCLUDES src
  SRC android/skin/qt/extended-pages/controller-lineedit.cpp
      android/skin/qt/extended-pages/controller-setting-page.cpp
      android/skin/qt/extended-pages/controller-setting-page.ui
      android/skin/qt/extended-pages/ray-offset-editor.cpp
      android/skin/qt/extended-pages/ray-offset-editor.ui
  DEPS aemu-ui-qt-base
       android-emu
       qemu-host-common-headers
       Qt${QT_VERSION_MAJOR}::Core
       Qt${QT_VERSION_MAJOR}::Widgets
       ui::gl-qt-bridge
       ui::widgets)