QT  += core gui

TARGET = hwAccelSetup

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

CONFIG += c++11

LIBS += -luser32 -lAdvapi32 -lShlwapi

INCLUDEPATH += $$PWD/accel
# You can make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

SOURCES += \
    accel/aehdmanager.cpp \
    accel/cpu_accelerator.cpp \
    accel/cpuaccelerator.cpp \
    accel/hypervmanager.cpp \
    accel/logger.cpp \
    accel/stringformat.cpp \
    accel/win32unicodestring.cpp \
    accel/win32utils.cpp \
    accel/x86_cpuid.cpp \
    main.cpp \
    mainwindow.cpp

HEADERS += \
    accel/aehdmanager.h \
    accel/cpu_accelerator.h \
    accel/cpuaccelerator.h \
    accel/hypervmanager.h \
    accel/logger.h \
    accel/stringformat.h \
    accel/win32unicodestring.h \
    accel/win32utils.h \
    accel/x86_cpuid.h \
    mainwindow.h

FORMS += \
    mainwindow.ui

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    resource.qrc

TRANSLATIONS += $$PWD/translations/zh_CN.ts
