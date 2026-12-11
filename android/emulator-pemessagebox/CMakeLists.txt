prebuilt(QT5)

set(WINDOWS_ICON ../images/emulator_icon.rc)
set(RESOURCE_QRC pemessagebox_resources.qrc)
set(PEMESSAGEBOX_SRC_ROOT ../android-ui/modules/aemu-ui-widgets/src)
set(PEMESSAGEBOX_DIR ${PEMESSAGEBOX_SRC_ROOT}/android/skin/qt)
android_add_executable(
    TARGET emulator-pemessagebox INSTALL .
    LICENSE Apache-2.0
    SRC
    ${WINDOWS_ICON}
    pemessage-main.cpp
    pemessage-localization.cpp
    pemessage-localization.h
    ${PEMESSAGEBOX_DIR}/pemessagebox.cpp
    ${PEMESSAGEBOX_DIR}/pemessagebox.h
    ${RESOURCE_QRC}
    DEPS
    android-emu-base
    android-emu-base-headers
    android-emu-files
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Svg
    Qt${QT_VERSION_MAJOR}::Widgets
)

target_include_directories(
    emulator-pemessagebox PRIVATE
    ${PEMESSAGEBOX_SRC_ROOT}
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
