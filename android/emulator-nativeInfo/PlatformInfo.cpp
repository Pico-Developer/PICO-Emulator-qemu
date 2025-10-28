// Copyright 2016 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "PlatformInfo.h"

#ifdef __linux__
#include "android/base/system/System.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>

#include <algorithm>
#include <memory>
#include <string_view>
#include <vector>

#include <ctype.h>
#elif _WIN32
#include <Windows.h>
#elif __APPLE__
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/param.h>
#include <sys/mount.h>
#endif

#include <iostream>
#include <fstream>
#include <sstream>

namespace android {

#ifdef __linux__

namespace {
struct XDeleter {
    void operator()(Display* d) const { XCloseDisplay(d); }
    void operator()(void* ptr) const { XFree(ptr); }
};
}

template <class T>
using XPtr = std::unique_ptr<T, XDeleter>;

// The following code is a slightly modified wmctrl code taken from
// https://github.com/geekless/wmctrl - GNU GPL 2 license

static std::vector<char> getXProperty(Display* disp,
                                      Window win,
                                      Atom xa_prop_type,
                                      const char* prop_name) {
    Atom xa_prop_name = XInternAtom(disp, prop_name, False);

    /* 1024 explanation (XGetWindowProperty manpage):
     *
     * long_length = Specifies the length in 32-bit multiples of the
     *               data to be retrieved.
     *
     * NOTE:  see
     * http://mail.gnome.org/archives/wm-spec-list/2003-March/msg00067.html
     * In particular:
     *
     * 	When the X window system was ported to 64-bit architectures, a
     * rather peculiar design decision was made. 32-bit quantities such
     * as Window IDs, atoms, etc, were kept as longs in the client side
     * APIs, even when long was changed to 64 bits.
     *
     */

    Atom xa_ret_type;
    int ret_format;
    unsigned long ret_nitems;
    unsigned long ret_bytes_after;
    unsigned char* ret_prop;
    if (XGetWindowProperty(disp, win, xa_prop_name, 0, 1024, False,
                           xa_prop_type, &xa_ret_type, &ret_format, &ret_nitems,
                           &ret_bytes_after, &ret_prop) != Success) {
        // Cannot get the property.
        return {};
    }

    // Create a RAII object to make sure |ret_prop| doesn't leak.
    const XPtr<unsigned char> retPropPtr(ret_prop);

    if (xa_ret_type != xa_prop_type) {
        return {};
    }

    unsigned long tmp_size = (ret_format / 8) * ret_nitems;
    /* Correct 64 Architecture implementation of 32 bit data */
    if (ret_format == 32) {
        tmp_size *= sizeof(long) / 4;
    }
    return std::vector<char>(ret_prop, ret_prop + tmp_size);
}

static std::string getLinuxWindowManagerName() {
    const XPtr<Display> disp(XOpenDisplay(nullptr));
    if (!disp) {
        return {};
    }

    std::vector<char> supWindowPtrAsChars =
            getXProperty(disp.get(), DefaultRootWindow(disp.get()),
                         XA_WINDOW, "_NET_SUPPORTING_WM_CHECK");
    if (supWindowPtrAsChars.empty()) {
        supWindowPtrAsChars =
                getXProperty(disp.get(), DefaultRootWindow(disp.get()),
                             XA_CARDINAL, "_WIN_SUPPORTING_WM_CHECK");
        if (supWindowPtrAsChars.empty()) {
            // Cannot get window manager info properties.
            return {};
        }
    }

    if (supWindowPtrAsChars.size() < sizeof(Window)) {
        // Bad size returned, has to be at least of a Window type size
        return {};
    }

    const auto supWindow =
            reinterpret_cast<const Window*>(supWindowPtrAsChars.data());

    std::vector<char> wmName = getXProperty(
            disp.get(), *supWindow,
            XInternAtom(disp.get(), "UTF8_STRING", False), "_NET_WM_NAME");
    if (wmName.empty()) {
        wmName =
                getXProperty(disp.get(), *supWindow, XA_STRING, "_NET_WM_NAME");
        if (wmName.empty()) {
            // Cannot get name of the window manager
            return {};
        }
    }

    return std::string(wmName.begin(), wmName.end());
}

static std::string getLinuxDesktopEnvironmentName() {
    using android::base::System;

    auto xdg = System::get()->envGet("XDG_CURRENT_DESKTOP");
    std::transform(xdg.begin(), xdg.end(), xdg.begin(), tolower);
    if (xdg.empty()) {
        // try another one...
        const auto gdm = System::get()->envGet("GDMSESSION");
        if (gdm.find("kde") != std::string::npos) {
            return "kde";
        } else if (gdm.empty()) {
            return "mate";
        }
    }
    if (xdg == "x-cinnamon") {
        return "cinnamon";
    }
    // the rest of them are pretty much the same as their name
    return xdg;
}

static std::string getLinuxCpuName() {
    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    std::string model_name;
    int cpuCount = 0;
    while (std::getline(cpuinfo, line)) {
        if (line.find("model name") != std::string::npos) {
            cpuCount++;
            if(cpuCount == 1 && model_name.empty()) {
                size_t pos = line.find(":");
                if (pos != std::string::npos) {
                    model_name = line.substr(pos + 2);
                }
            }
        }
    }

    cpuinfo.close();

    std::stringstream ss;
    ss << model_name << " x " << cpuCount;
    model_name = ss.str();
    return model_name;
}

static std::string getLinuxOsVersion(){
    std::ifstream lsbInfo("/etc/lsb-release");
    std::string line;
    std::string osDiscription;
    while (std::getline(lsbInfo, line)) {
        if (line.find("DISTRIB_DESCRIPTION") != std::string::npos) {
            size_t pos = line.find("=");
            if (pos != std::string::npos) {
                osDiscription = line.substr(pos + 2);
                break;
            }
        }
    }

    lsbInfo.close();
    if(!osDiscription.empty()) {
        //delete last \"
        osDiscription.erase(osDiscription.length() - 1);
    }
    return osDiscription;
}

static int getLinuxDiskInfo(DiskInfo *diskPtr) {
#define DISK_INFO_CMD "df -P -l -x iso9660 -x iso9600 | awk \'{if(NR!=1 && NF==6) print $2\" \"$3\" \"$6 }\'"
    FILE *fp = popen(DISK_INFO_CMD, "r");
    if(fp == NULL) {
        return -1;
    }
    diskPtr->allItem = {0};
    memcpy(diskPtr->allItem.diskName, "total", 6);
    DiskItem item = {0};

    while( fscanf(fp, "%lu %lu %s", &item.diskTotal, &item.diskUse, item.diskName) == 3) {
        item.diskUsePer = ceil(item.diskUse*100.0/item.diskTotal);
        diskPtr->items.push_back(item);

        diskPtr->allItem.diskTotal += item.diskTotal;
        diskPtr->allItem.diskUse += item.diskUse;
    }

    diskPtr->allItem.diskUsePer = ceil(diskPtr->allItem.diskUse*100.0/diskPtr->allItem.diskTotal);
    pclose(fp);
    return 0;
}

static int getLinuxMemoryInfo(MemoryInfo *memInfo) {
    FILE* file = fopen("/proc/meminfo", "r");
    if (file == NULL) {
        perror("Failed to open /proc/meminfo");
        return -1;
    }

    char line[256];
    unsigned long total_memory_size = 0, avail_memory_size = 0, free_memory_size = 0;
    int hasTotal = 0, hasAvail = 0, hasFree = 0;
    while (fgets(line, sizeof(line), file)) {
        if(total_memory_size == 0) {
            hasTotal = sscanf(line, "MemTotal: %lu", &total_memory_size);
        }

        if(avail_memory_size == 0) {
            hasAvail = sscanf(line, "MemAvailable: %lu", &avail_memory_size);
        }

        if(free_memory_size == 0) {
            hasFree = sscanf(line, "MemFree: %lu", &free_memory_size);
        }

        if(hasTotal > 0 && hasAvail > 0 && hasFree > 0) {
            memInfo->totalMemory = total_memory_size + free_memory_size;
            memInfo->availMemory = avail_memory_size;
            break;
        }
    }

    fclose(file);
    if(total_memory_size > 0 && avail_memory_size > 0) {
        return 0;
    }
    return -1;
}
#elif _WIN32
static std::string getWindowsCpuName() {
    HKEY hKey;
    DWORD cpuCount = 0;
    std::string cpuInfo;

    // 打开注册表项
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        // 读取注册表键值
        if (RegQueryInfoKeyA(hKey, nullptr, nullptr, nullptr, &cpuCount, nullptr,
                             nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        }
        // 关闭注册表项
        RegCloseKey(hKey);
    }

    // 打开注册表项
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        char value[MAX_PATH];
        DWORD dataSize = sizeof(value);

        // 读取注册表键值
        if (RegQueryValueExA(hKey, "ProcessorNameString", nullptr, nullptr, reinterpret_cast<LPBYTE>(value), &dataSize) == ERROR_SUCCESS) {
            cpuInfo = value;
        }
        // 关闭注册表项
        RegCloseKey(hKey);
    }

    std::stringstream ss;
    ss << cpuInfo << " x " << cpuCount;
    printf("windows cpu info: %s\n", ss.str().c_str());
    return ss.str();
}

static int getWindowsMemoryInfo(MemoryInfo *memInfo) {
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    memInfo->totalMemory = (ms.ullTotalPhys >> 10);
    memInfo->availMemory = (ms.ullAvailPhys >> 10);
    return 0;
}

static std::string getWindowsOsVersion() {
     HKEY hKey;
     std::string osVersion = "Unknown";
    // 打开注册表项
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        char value[MAX_PATH];
        DWORD dataSize = sizeof(value);

        // 读取注册表键值
        if (RegQueryValueExA(hKey, "ProductName", nullptr, nullptr, reinterpret_cast<LPBYTE>(value), &dataSize) == ERROR_SUCCESS) {
            osVersion = value;
        }
        // 关闭注册表项
        RegCloseKey(hKey);
    }
    return osVersion;
}

static int getWindowsDiskInfo(DiskInfo* diskInfo) {
    char drives[256];
    DWORD drivesSize = GetLogicalDriveStringsA(sizeof(drives), drives);

    diskInfo->allItem = {0};
    memcpy(diskInfo->allItem.diskName, "total", 6);
    if (drivesSize > 0) {
        char* drive = drives;
        DiskItem item = {0};
        while (*drive) {
            ULARGE_INTEGER available, total, free;
            if (GetDiskFreeSpaceExA(drive, &available, &total, &free)) {
                memcpy(item.diskName, drive, strlen(drive));
                item.diskTotal = (total.QuadPart >> 10);
                item.diskUse = ((total.QuadPart - available.QuadPart) >> 10);
                item.diskUsePer = ceil(item.diskUse * 100.0 / item.diskTotal);
                diskInfo->items.push_back(item);
                diskInfo->allItem.diskTotal += item.diskTotal;
                diskInfo->allItem.diskUse += item.diskUse;
            }
            drive += strlen(drive) + 1;
        }
        diskInfo->allItem.diskUsePer = ceil(diskInfo->allItem.diskUse * 100.0 / diskInfo->allItem.diskTotal);
    }

    return 0;
}

#elif __APPLE__
static std::string getMacCPUName() {
    char cpuModel[256] = {0};
    size_t size = sizeof(cpuModel);
    sysctlbyname("machdep.cpu.brand_string", &cpuModel, &size, NULL, 0);
    return cpuModel;  
}

static std::string getMacOsVersion() {
FILE* fp = popen("sw_vers -productName;sw_vers -productVersion", "r");
    char buffer[256] = {0};
    std::stringstream ss;
    while(fgets(buffer, sizeof(buffer), fp) != NULL) {
        ss << buffer;
    }
    fclose(fp);
    return ss.str();
}

static int getMacMemoryInfo(MemoryInfo *memInfo) {
     int mib[2];
    size_t len;
    unsigned long long mem_size;
    unsigned long long mem_available;

    mib[0] = CTL_HW;
    mib[1] = HW_MEMSIZE;
    len = sizeof(mem_size);
    sysctl(mib, 2, &mem_size, &len, NULL, 0);

    mib[0] = CTL_HW;
    mib[1] = HW_USERMEM;
    len = sizeof(mem_available);
    sysctl(mib, 2, &mem_available, &len, NULL, 0);
    memInfo->totalMemory = (mem_size >> 10); //kb
    memInfo->availMemory = (mem_available >> 10); //kb
    return 0;
}

static int getMacDiskInfo(DiskInfo *diskPtr) {
    struct statfs buf;
    const char* path = "/";
    diskPtr->allItem = {0};
    if(statfs(path, &buf) == 0) {
        memcpy(diskPtr->allItem.diskName, "total", 6);
        diskPtr->allItem.diskTotal = ((buf.f_bsize * buf.f_blocks) >> 10);
        diskPtr->allItem.diskUse = ((buf.f_bsize * buf.f_blocks - buf.f_bsize * buf.f_bavail) >> 10);
        diskPtr->allItem.diskUsePer = ceil(diskPtr->allItem.diskUse * 100.0 / diskPtr->allItem.diskTotal);
    }
    return 0;
}
#endif

std::string getWindowManagerName() {
#ifdef _WIN32
    return "Windows";
#elif defined(__APPLE__)
    return "Mac";
#elif defined(__linux__)
    return getLinuxWindowManagerName();
#else
    #error Unsupported platform
#endif
}


std::string getDesktopEnvironmentName() {
#ifdef _WIN32
    return "Windows";
#elif defined(__APPLE__)
    return "Mac";
#elif defined(__linux__)
    return getLinuxDesktopEnvironmentName();
#else
    #error Unsupported platform
#endif
}

std::string getNativeCPUName() {
#ifdef _WIN32
    return getWindowsCpuName();
#elif defined(__APPLE__)
    return getMacCPUName();
#elif defined(__linux__)
    return getLinuxCpuName();
#else
#error Unsupported platform
#endif
}

std::string getOsVersion()
{
#ifdef _WIN32
    return getWindowsOsVersion();
#elif defined(__APPLE__)
    return getMacOsVersion();
#elif defined(__linux__)
    return getLinuxOsVersion();
#else
#error Unsupported platform
#endif
}

int getDisInfo(DiskInfo *diskPtr)
{
#ifdef _WIN32
    return getWindowsDiskInfo(diskPtr);
#elif defined(__APPLE__)
    return getMacDiskInfo(diskPtr);
#elif defined(__linux__)
    return getLinuxDiskInfo(diskPtr);
#else
#error Unsupported platform
#endif
}

int getMemoryInfo(MemoryInfo *memInfo)
{
#ifdef _WIN32
    return getWindowsMemoryInfo(memInfo);
#elif defined(__APPLE__)
    return getMacMemoryInfo(memInfo);
#elif defined(__linux__)
    return getLinuxMemoryInfo(memInfo);
#else
#error Unsupported platform
#endif
}

}  // namespace android
