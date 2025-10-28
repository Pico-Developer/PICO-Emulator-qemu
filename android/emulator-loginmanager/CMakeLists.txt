prebuilt(QT5)

set(WINDOWS_ICON ../images/emulator_icon.rc)
set(RESOURCE_QRC ../android-ui/modules/aemu-ui-qt/src/android/skin/qt/resources.qrc)
android_add_executable(
    TARGET emulator-loginmanager INSTALL .
    LICENSE Apache-2.0
    SRC
        ${WINDOWS_ICON}
        ${RESOURCE_QRC}
        loginmanager-main.cpp
        AccountLogger.cpp

    DEPS
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Gui
    Qt${QT_VERSION_MAJOR}::Svg
    Qt${QT_VERSION_MAJOR}::Widgets
)

if(QT_VERSION_MAJOR EQUAL 6)
    target_link_libraries(emulator-loginmanager)
endif()

android_target_dependency(emulator-loginmanager all QT5_SHARED_DEPENDENCIES)
android_target_properties(emulator-loginmanager all "${QT5_SHARED_PROPERTIES}")

android_target_dependency(emulator-loginmanager all RUNTIME_OS_DEPENDENCIES)
android_target_properties(emulator-loginmanager all "${RUNTIME_OS_PROPERTIES}")
