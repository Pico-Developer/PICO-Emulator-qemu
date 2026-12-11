/* Copyright (C) 2016 The Android Open Source Project
 **
 ** This software is licensed under the terms of the GNU General Public
 ** License version 2, as published by the Free Software Foundation, and
 ** may be copied, distributed, and modified under those terms.
 **
 ** This program is distributed in the hope that it will be useful,
 ** but WITHOUT ANY WARRANTY; without even the implied warranty of
 ** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 ** GNU General Public License for more details.
 */

#include <vector>
#include <windows.h>
#include "android/skin/qt/windows-native-window.h"
#include "android/skin/qt/vsync-adjust.h"
#include "android/utils/debug.h"

#define FULLY_OBSCURED_RATIO 0.9
#define DEBUG 0

struct MonitorData {
    HMONITOR hMonitor;
    RECT rcMonitor;
    RECT rcWork;
    bool isPrimary;
};
std::vector<MonitorData> g_monitors;

static void dlogWithTime(int level, const char* fmt, ...) {
#if DEBUG
    SYSTEMTIME st;
    GetLocalTime(&st);
    char timestamp[30];
    snprintf(timestamp, sizeof(timestamp), "%02d:%02d:%02d.%03d",
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    char message[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    if (level == 0) {
        dinfo("[%s] %s", timestamp, message);
    } else {
        dwarning("[%s] %s", timestamp, message);
    }
#endif
}

int numHeldMouseButtons() {

    // We care about the left and right mouse buttons because these functions
    // query the physical mouse state, but those buttons can be re-mapped in
    // the system virtually.
    int numHeld = 0;
    if (GetKeyState(VK_LBUTTON) & 0x80) {
        numHeld++;
    }
    if (GetKeyState(VK_RBUTTON) & 0x80) {
        numHeld++;
    }
    return numHeld;
}

double CalculateRgnArea(HRGN hRgn) {
    if (!hRgn || hRgn == (HRGN)ERROR_INVALID_HANDLE) {
        return -1;
    }

    DWORD dwBufferSize = GetRegionData(hRgn, 0, NULL);
    if (dwBufferSize == 0) {
        return -1;
    }

    PRGNDATA pRgnData = (PRGNDATA)LocalAlloc(LPTR, dwBufferSize);
    if (!pRgnData) {
        return -1;
    }

    BOOL bSuccess = GetRegionData(hRgn, dwBufferSize, pRgnData);
    if (!bSuccess) {
        LocalFree(pRgnData);
        return -1;
    }

    double dTotalArea = 0.0;
    const RGNDATAHEADER& rgnHeader = pRgnData->rdh;
    PRECT pRects = reinterpret_cast<PRECT>(pRgnData->Buffer);

    for (DWORD i = 0; i < rgnHeader.nCount; ++i) {
        RECT rc = pRects[i];
        int32_t nWidth = rc.right - rc.left;
        int32_t nHeight = rc.bottom - rc.top;
        if (nWidth > 0 && nHeight > 0) {
            dTotalArea += static_cast<double>(nWidth * nHeight);
        }
    }

    LocalFree(pRgnData);
    return dTotalArea;
}

BOOL CALLBACK MonitorEnumProc(HMONITOR hMonitor, HDC hdcMonitor, LPRECT lprcMonitor, LPARAM dwData) {
    MONITORINFOEX mi = { 0 };
    mi.cbSize = sizeof(MONITORINFOEX);
    if (GetMonitorInfo(hMonitor, &mi)) {
        MonitorData data;
        data.hMonitor = hMonitor;
        data.rcMonitor = mi.rcMonitor;
        data.rcWork = mi.rcWork;
        data.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        g_monitors.push_back(data);
    }
    return TRUE;
}

void GetAllMonitorsInfo() {
    if (g_monitors.empty()) {
        EnumDisplayMonitors(NULL, NULL, MonitorEnumProc, 0);
    }
}

int getWindowObscurationState(void* hwnd) {
    HWND currentHwnd = (HWND)hwnd;
    // 1. Find top level window
    HWND hTopLevelWnd = currentHwnd;
    while (GetParent(hTopLevelWnd) != NULL && GetParent(hTopLevelWnd) != GetDesktopWindow()) {
        hTopLevelWnd = GetParent(hTopLevelWnd);
    }
    if (!hTopLevelWnd || !IsWindow(hTopLevelWnd)) {
        dlogWithTime(1, "Invalid window handle");
        return INVALID_STATE;
    }
    // 2. Foreground window means not obscured
    HWND hForeground = GetForegroundWindow();
    if (hForeground == hTopLevelWnd || IsChild(hTopLevelWnd, hForeground)) {
        dlogWithTime(1, "Focus window, not obscured");
        return NO_OBSCURED_STATE;
    }
    // 3. Window is not visible, fully obscured
    if (IsIconic(hTopLevelWnd) || !IsWindowVisible(hTopLevelWnd)) {
        dlogWithTime(1, "Window is minimized or not visible");
        return FULLY_OBSCURED_STATE;
    }

    RECT currentRect = {0};
    HRGN targetRgn = NULL;
    HRGN visibleRgn = NULL;
    HRGN tempRgn = NULL;
    HRGN aboveRgns = NULL;
    HRGN diffRgn = NULL;
    PRGNDATA pRgnData = NULL;
    int obscuredState = NO_OBSCURED_STATE;
    bool hasOverlap = false;

    if (!GetWindowRect(hTopLevelWnd, &currentRect)) {
        dlogWithTime(1, "GetWindowRect failed");
        obscuredState = INVALID_STATE;
        goto CLEANUP;
    }

    targetRgn = CreateRectRgn(currentRect.left, currentRect.top, currentRect.right, currentRect.bottom);
    double targetArea = CalculateRgnArea(targetRgn);
    if (targetArea <= 0.0) {
        dlogWithTime(1, "Target window area is zero\n");
        obscuredState = INVALID_STATE;
        goto CLEANUP;
    }
    const double triggerThreshold = targetArea * (1.0 - FULLY_OBSCURED_RATIO);
    // 4. Get visible region of all monitors
    GetAllMonitorsInfo();
    // 5. Combine visible regions of the window with monitors
    visibleRgn = CreateRectRgn(0, 0, 0, 0);
    tempRgn = CreateRectRgn(0, 0, 0, 0);
    for (size_t i = 0; i < g_monitors.size(); i++) {
        const auto& monitor = g_monitors[i];
        RECT overlapRect;
        if (IntersectRect(&overlapRect, &currentRect, &monitor.rcMonitor)) {
            SetRectRgn(tempRgn, overlapRect.left, overlapRect.top, overlapRect.right, overlapRect.bottom);
            CombineRgn(visibleRgn, visibleRgn, tempRgn, RGN_OR);
        }
    }
    // 6. Calculate visible area of the window and determine obscured state(by screen boundary)
    double visibleArea = CalculateRgnArea(visibleRgn);
    if (visibleArea < 0) {
        dlogWithTime(1, "CalculateRgnArea failed\n");
        obscuredState = INVALID_STATE;
        goto CLEANUP;
    } else if (visibleArea < triggerThreshold) {
        dlogWithTime(0, "Fully obscured with 90%%");
        obscuredState = FULLY_OBSCURED_STATE;
        goto CLEANUP;
    } else if (visibleArea < targetArea) {
        dlogWithTime(0, "Partially obscured");
        obscuredState = PARTIAL_OBSCURED_STATE;
    }
    // 7. Get visible rects of visible region
    DWORD dwBufferSize = GetRegionData(visibleRgn, 0, NULL);
    if (dwBufferSize == 0) {
        dlogWithTime(1, "GetRegionData failed");
        obscuredState = INVALID_STATE;
        goto CLEANUP;
    }
    pRgnData = (PRGNDATA)LocalAlloc(LPTR, dwBufferSize);
    if (!pRgnData) {
        dlogWithTime(1, "LocalAlloc failed");
        obscuredState = INVALID_STATE;
        goto CLEANUP;
    }
    BOOL bSuccess = GetRegionData(visibleRgn, dwBufferSize, pRgnData);
    if (!bSuccess) {
        dlogWithTime(1, "GetRegionData of visibleRgn failed");
        obscuredState = INVALID_STATE;
        goto CLEANUP;
    }
    const RGNDATAHEADER& rgnHeader = pRgnData->rdh;
    PRECT pRects = reinterpret_cast<PRECT>(pRgnData->Buffer);

    // 8. Check if there is any window above the visible region
    aboveRgns = CreateRectRgn(0, 0, 0, 0);
    diffRgn = CreateRectRgn(0, 0, 0, 0);
    HWND hAboveWnd = hTopLevelWnd;
    char szTitle[256] = {0};
    char szClass[256] = {0};

    /*Retrieves a handle to the next or previous window in the Z-Order.
      The next window is below the specified window; the previous window is above.
      If the specified window is a topmost window, the function searches for a topmost window.
      If the specified window is a top-level window, the function searches for a top-level window.
      If the specified window is a child window, the function searches for a child window.*/
    while ((hAboveWnd = GetNextWindow(hAboveWnd, GW_HWNDPREV)) != NULL) {
        if (!IsWindowVisible(hAboveWnd)) {
            continue;
        }
        // skip child window
        if (GetParent(hAboveWnd) == hTopLevelWnd) {
            continue;
        }
        GetClassNameA(hAboveWnd, szClass, sizeof(szClass));
        if (strcmp(szClass, "XamlExplorerHostIslandWindow") == 0) {
            continue;
        }

        RECT aboveRect;
        if (!GetWindowRect(hAboveWnd, &aboveRect)) {
            continue;
        }

        RECT intersection;
        for (DWORD i = 0; i < rgnHeader.nCount; ++i) {
            RECT rc = pRects[i];
            if (IntersectRect(&intersection, &rc, &aboveRect)) {
                hasOverlap = true;
                SetRectRgn(tempRgn, intersection.left, intersection.top, intersection.right, intersection.bottom);
                CombineRgn(aboveRgns, aboveRgns, tempRgn, RGN_OR);

                int combineResult = CombineRgn(diffRgn, targetRgn, aboveRgns, RGN_DIFF);
                if (combineResult == ERROR) {
                    dlogWithTime(1, "CombineRgn failed\n");
                    obscuredState = INVALID_STATE;
                    goto CLEANUP;
                } else if (combineResult == NULLREGION) {
                    dlogWithTime(0, "Full obscured");
                    obscuredState = FULLY_OBSCURED_STATE;
                    goto CLEANUP;
                } else {
                    double diffArea = CalculateRgnArea(diffRgn);
                    if (diffArea < 0) {
                        dlogWithTime(1, "CalculateRgnArea failed\n");
                        obscuredState = INVALID_STATE;
                        goto CLEANUP;
                    } else if (diffArea < triggerThreshold) {
                        dlogWithTime(0, "Fully obscured with 90%%");
                        obscuredState = FULLY_OBSCURED_STATE;
                        goto CLEANUP;
                    }
                }
            }
        }
    }

    if (obscuredState == NO_OBSCURED_STATE && hasOverlap) {
        dlogWithTime(0, "Partially obscured");
        obscuredState = PARTIAL_OBSCURED_STATE;
    }
    if (obscuredState == NO_OBSCURED_STATE) {
        dlogWithTime(0, "Not obscured");
    }

CLEANUP:
    if (targetRgn) DeleteObject(targetRgn);
    if (visibleRgn) DeleteObject(visibleRgn);
    if (aboveRgns) DeleteObject(aboveRgns);
    if (tempRgn) DeleteObject(tempRgn);
    if (diffRgn) DeleteObject(diffRgn);
    if (pRgnData) LocalFree(pRgnData);
    return obscuredState;
}