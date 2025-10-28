prebuilt(QT5)

set(WINDOWS_ICON ../images/emulator_icon.rc)
set(RESOURCE_QRC ../android-ui/modules/aemu-ui-qt/src/android/skin/qt/resources.qrc)
android_add_executable(
    TARGET emulator-pemessagebox INSTALL .
    LICENSE Apache-2.0
    SRC ${WINDOWS_ICON} pemessage-main.cpp ${RESOURCE_QRC}
    DEPS
    android-emu-base
    android-emu-base-headers
    android-emu-files
    emulator-libui
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Svg
    ui::widgets
)

android_target_dependency(emulator-pemessagebox all QT5_SHARED_DEPENDENCIES)
android_target_properties(emulator-pemessagebox all "${QT5_SHARED_PROPERTIES}")

android_target_dependency(emulator-pemessagebox all RUNTIME_OS_DEPENDENCIES)
android_target_properties(emulator-pemessagebox all "${RUNTIME_OS_PROPERTIES}")

set(EMU_MESSAGEBOX android-emu-messagebox)
android_add_library(
    TARGET ${EMU_MESSAGEBOX}
    LICENSE Apache-2.0
    SRC ShowMessageBox.cpp
    DEPS android-emu-base android-emu-base-headers android-emu-files
)

target_include_directories(
    ${EMU_MESSAGEBOX}
    PUBLIC . ${CMAKE_CURRENT_BINARY_DIR}
)
