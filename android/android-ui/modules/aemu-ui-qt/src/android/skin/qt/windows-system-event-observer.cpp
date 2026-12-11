#include "android/skin/qt/system-event-observer.h"
#include <windows.h>

static HPOWERNOTIFY sPowerNotify = nullptr;

void addSystemEventObserver(void* window, SystemWakeUpCallback callback) {
    // callback is not used, but it's required by the interface.
    // we handle power event in native event filter.
    HWND hwnd = reinterpret_cast<HWND>(window);
    if (hwnd) {
        sPowerNotify = RegisterSuspendResumeNotification(
            hwnd,
            DEVICE_NOTIFY_WINDOW_HANDLE
        );
    }
}

void removeSystemEventObserver() {
    if (sPowerNotify) {
        UnregisterSuspendResumeNotification(sPowerNotify);
        sPowerNotify = nullptr;
    }
}
