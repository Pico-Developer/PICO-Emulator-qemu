#include "aemu/base/gtop.h"

#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>

#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN 1
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#else
#include <pthread.h>
#endif

#ifdef __APPLE__
#include <mach/task.h>
#include <os/proc.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
#endif

#ifndef _WIN32
#include <dlfcn.h>
#endif

#ifndef __APPLE__
#include <nvml.h>
#endif
#define ANSI_COLOR_RED     "\x1b[31m"
#define ANSI_COLOR_YELLOW "\x1b[33m"
#define ANSI_COLOR_WHITE  "\x1b[37m"
#define ANSI_COLOR_RESET  "\x1b[0m"

#define GTOP_DEBUG 0

#if GTOP_DEBUG
#define ERR(fmt, ...) fprintf(stderr, ANSI_COLOR_RED "[ERR] " fmt ANSI_COLOR_RESET "\n", ##__VA_ARGS__)
#define WARN(fmt, ...) fprintf(stderr, ANSI_COLOR_YELLOW "[WARN] " fmt ANSI_COLOR_RESET "\n", ##__VA_ARGS__)
#define INFO(fmt, ...) fprintf(stderr, ANSI_COLOR_WHITE "[INFO] " fmt ANSI_COLOR_RESET "\n", ##__VA_ARGS__)

#else
#define ERR(fmt, ...)
#define WARN(fmt, ...)
#define INFO(fmt, ...)

#endif

#define B2K(x) ((x) / 1024)
#define B2M(x) ((x) / 1024 / 1024)

#if defined(__linux__) || defined(__APPLE__)
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
void print_stack_trace() {
    void *callstack[128];
    int frames = backtrace(callstack, 128);
    char **strs = backtrace_symbols(callstack, frames);

    if (strs == NULL) {
        WARN("backtrace_symbols");
        return;
    }

    WARN("Stack Trace:\n");
    for (int i = 0; i < frames; i++) {
        WARN("%s\n", strs[i]);
    }

    free(strs);
}
#endif

namespace android {
namespace base {

std::unordered_map<int64_t, ThreadGraphicInfo*> gThreadGraphicInfoMap;
std::unordered_map<std::string, ThreadGraphicInfo*> gProcGraphicInfoMap;

static std::unordered_map<int64_t, std::unordered_map<int64_t, GtopVkMemoryInfo>> gVkDevice2VkDeviceMemory2SizeMap[GTOP_DOMAIN_MAX];
static std::unordered_map<int64_t, std::unordered_map<int64_t, int64_t>> gVkDevice2VkImage2ThreadIdMap[GTOP_DOMAIN_MAX];
static std::unordered_map<int64_t, std::unordered_map<int64_t, int64_t>> gVkDevice2VkImageView2ThreadIdMap[GTOP_DOMAIN_MAX];
static std::unordered_map<int64_t, std::unordered_map<int64_t, int64_t>> gVkDevice2VkBuffer2ThreadIdMap[GTOP_DOMAIN_MAX];
static std::unordered_map<int64_t, std::unordered_map<int64_t, int64_t>> gVkDevice2VkBufferView2ThreadIdMap[GTOP_DOMAIN_MAX];

int gtop_level = -1;
int gtop_hook_domain = -1;

#ifdef _WIN32
    SRWLOCK gThreadGraphicInfoMapLock = SRWLOCK_INIT;
#else
    pthread_mutex_t gThreadGraphicInfoMapLock = PTHREAD_MUTEX_INITIALIZER;
#endif

void lock() {
#ifdef _WIN32
        ::AcquireSRWLockExclusive(&gThreadGraphicInfoMapLock);
#else
        ::pthread_mutex_lock(&gThreadGraphicInfoMapLock);
#endif
}

void unlock() {
#ifdef _WIN32
        ::ReleaseSRWLockExclusive(&gThreadGraphicInfoMapLock);
#else
        ::pthread_mutex_unlock(&gThreadGraphicInfoMapLock);
#endif
}

ThreadGraphicInfo totalInfo = {.guestProcName = "Total"};

static char *gtopDataBuf = nullptr;

#if defined(_WIN32) || defined(__linux__)

static bool nvmlInitialized = false;

bool initNvml() {
    nvmlReturn_t result = nvmlInit();
    if (result == NVML_SUCCESS || result == NVML_ERROR_ALREADY_INITIALIZED) {
        nvmlInitialized = true;
        return true;
    }
    return false;
}

void shutdownNvml() {
    if (nvmlInitialized) {
        nvmlShutdown();
        nvmlInitialized = false;
    }
}

bool getNvmlInitializedState(){
    return nvmlInitialized;
}
#endif

inline static int64_t getQemuGpuMem() {
    int64_t sizeBytes = 0;
#if defined(__APPLE__)

    task_t task = mach_task_self();

    if (task != MACH_PORT_NULL) {
        task_vm_info_data_t task_vm_info;
        mach_msg_type_number_t task_size = TASK_VM_INFO_COUNT;
        if (task_info(task, TASK_VM_INFO, (task_info_t)&task_vm_info, &task_size) == KERN_SUCCESS) {
    #ifdef TASK_VM_INFO_REV3_COUNT  // check for rev3 version of task_vm_info
            if (task_size >= TASK_VM_INFO_REV3_COUNT) {
                sizeBytes = task_vm_info.ledger_tag_graphics_footprint + \
                            task_vm_info.ledger_tag_graphics_footprint_compressed;
            }
            else
    #endif
                sizeBytes = task_vm_info.phys_footprint;
            return sizeBytes;
        } else {
            fprintf(stderr, "Failed to get qemu task info for process\n");
        }
    }

#elif defined(__linux__)
    nvmlReturn_t result;
    nvmlDevice_t device;

    result = nvmlInit();
    if (result != NVML_SUCCESS) {
        fprintf(stderr, "Failed to initialize NVML: %s\n", nvmlErrorString(result));
        return 0;
    }

    result = nvmlDeviceGetHandleByIndex(0, &device);
    if (result != NVML_SUCCESS) {
        fprintf(stderr, "Failed to get device handle: %s\n", nvmlErrorString(result));
        nvmlShutdown();
        return 0;
    }

    pid_t pid = getpid();
    nvmlProcessInfo_t processes[64];
    unsigned int infoCount = 64;

    result = nvmlDeviceGetGraphicsRunningProcesses(device, &infoCount, processes);
    if (result != NVML_SUCCESS) {
        fprintf(stderr, "Failed to get GPU processes: %s\n", nvmlErrorString(result));
        nvmlShutdown();
        return 0;
    }

    for (unsigned int i = 0; i < infoCount; i++) {
        if (processes[i].pid == pid) {
            sizeBytes = processes[i].usedGpuMemory;
            break;
        }
    }

    nvmlShutdown();
    return sizeBytes;

#elif defined(_WIN32)
    DWORD pid = GetCurrentProcessId();
    long long totalBytes = 0;

    PDH_HQUERY hQuery;
    if (PdhOpenQuery(NULL, 0, &hQuery) != ERROR_SUCCESS) {
        return 0;
    }

    // Add GPU Process Memory Local Usage Counter
    PDH_HCOUNTER hCounter;
    if (PdhAddCounterW(hQuery, L"\\GPU Process Memory(*)\\Local Usage", 0,
                       &hCounter) != ERROR_SUCCESS) {
        PdhCloseQuery(hQuery);
        return 0;
    }

    if (PdhCollectQueryData(hQuery) != ERROR_SUCCESS) {
        PdhCloseQuery(hQuery);
        return 0;
    }

    PDH_FMT_COUNTERVALUE_ITEM_W* pItems = nullptr;
    DWORD dwBufferSize = 0, dwItemCount = 0;

    if (PdhGetFormattedCounterArrayW(hCounter, PDH_FMT_LARGE, &dwBufferSize,
                                     &dwItemCount, pItems) == PDH_MORE_DATA) {
        pItems = (PDH_FMT_COUNTERVALUE_ITEM_W*)malloc(dwBufferSize);
        if (pItems && PdhGetFormattedCounterArrayW(hCounter, PDH_FMT_LARGE,
                                                   &dwBufferSize, &dwItemCount,
                                                   pItems) == ERROR_SUCCESS) {
            for (DWORD i = 0; i < dwItemCount; i++) {
                DWORD instPid = 0;
                wchar_t* name = pItems[i].szName;

                // fwprintf(stdout, L"PDH Instance: %ls => %lld bytes\n", name,
                //          pItems[i].FmtValue.largeValue);

                // Format: pid_43440_luid_0x00000000_0x0001495b_phys_0
                if (wcsncmp(name, L"pid_", 4) == 0) {
                    instPid = _wtoi(name + 4);
                } else {
                    wchar_t* pidStart = wcsrchr(name, L'(');
                    if (pidStart) {
                        instPid = _wtoi(pidStart + 1);
                    }
                }

                if (instPid == pid) {
                    totalBytes += pItems[i].FmtValue.largeValue;
                }
            }
            sizeBytes = totalBytes;
        }
    }

    if (pItems) {
        free(pItems);
    }

    PdhCloseQuery(hQuery);
    return sizeBytes;
#endif

    return 0;
}

int64_t getGpuFreeMem() {
#if defined(__APPLE__)

    mach_port_t host_port = mach_host_self();
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    vm_statistics64_data_t vm_stat;

    if (host_statistics64(host_port, HOST_VM_INFO64, (host_info64_t)&vm_stat, &count) != KERN_SUCCESS) {
        return 0;
    }

    uint64_t free_memory = (int64_t)vm_stat.free_count + (int64_t)vm_stat.inactive_count;
    return free_memory * sysconf(_SC_PAGESIZE);

#elif defined(_WIN32) || defined(__linux__)
    if (!nvmlInitialized) {
        // fprintf(stderr,"NVML not initialized!\n");
        return 0;
    }

    nvmlDevice_t device;
    nvmlMemory_t memInfo;

    nvmlReturn_t result = nvmlDeviceGetHandleByIndex(0, &device);
    if (result != NVML_SUCCESS) {
        fprintf(stderr,"Failed to get device handle: %s\n", nvmlErrorString(result));
        return 0;
    }

    result = nvmlDeviceGetMemoryInfo(device, &memInfo);
    if (result != NVML_SUCCESS) {
        fprintf(stderr,"Failed to get memory info: %s\n", nvmlErrorString(result));
        return 0;
    }

    return memInfo.free;

#endif

}

int64_t getCurrentHostTid() {
    int64_t res = 0;

#if defined(__linux__) || defined(__APPLE__)
    pthread_t tid = pthread_self();
    // POSIX doesn't require pthread_t to be a numeric type.
    // Instead, just pick up the first sizeof(int64_t) bytes as the "id".
    static_assert(sizeof(tid) >= sizeof(int64_t),
                  "Expected pthread_t to be at least sizeof(int64_t) wide");
    res = *reinterpret_cast<int64_t*>(&tid);
    // res = syscall(SYS_gettid);

#else
    res = static_cast<int64_t>(GetCurrentThreadId());
#endif

    return res;
}

inline static bool isThreadAlive(int64_t hostTid) {
#if defined(__APPLE__)
    int kill_rc = pthread_kill((pthread_t)hostTid, 0);

    if(kill_rc == ESRCH) {
        printf("the specified thread did not exists or already quit\n");
        return false;
    } else if (kill_rc == EINVAL) {
        printf("signal is invalid\n");
        return true;
    } else {
        printf("the specified thread is alive\n");
        return true;
    }

#elif defined(__linux__)

#elif defined(_WIN32)

#endif
}

int getGtopLevel() {
    if (gtop_level != -1) return gtop_level;
    gtop_level = 0;
    char *gtop_level_string = gtop_level_string = getenv("GTOP_LEVEL");
	if (gtop_level_string) {
        if (!strcmp(gtop_level_string, "1")) {
            gtop_level = 1;
        } else if (!strcmp(gtop_level_string, "2")) {
            gtop_level = 2;
        }
    }
    return gtop_level;
}

int getGtopHookDomain() {
    if (gtop_hook_domain != -1) return gtop_hook_domain;
    // default hook angle
    gtop_hook_domain = 1;
    char *gtop_domain_string = gtop_domain_string = getenv("GTOP_HOOK_DOMAIN");
    if (gtop_domain_string) {
        if (!strcmp(gtop_domain_string, "0")) {
            gtop_hook_domain = 0;
        } else if (!strcmp(gtop_domain_string, "1")) {
            gtop_hook_domain = 1;
        } else if (!strcmp(gtop_domain_string, "2")) {
            gtop_hook_domain = 2;
        } else if (!strcmp(gtop_domain_string, "3")) {
            gtop_hook_domain = 3;
        }
    }
    return gtop_hook_domain;
}

inline void addProcGraphicInfo(std::string procName) {
    if (gProcGraphicInfoMap.count(procName) > 0) {
        return;
    }
    ThreadGraphicInfo *info = new ThreadGraphicInfo();
    info->guestProcName = procName;
    info->threadCount = 0;
    info->hostTidSet.clear();
    info->guestTid = -1;
    info->hostTid = -1;
    gProcGraphicInfoMap.insert({procName, info});
}

// bool canEraseProcGraphicInfo(std::string procName) {
//     if (gProcGraphicInfoMap.count(procName) == 0) {
//         fprintf(stderr, "procName: %s not found\n", procName.c_str());
//         return false;
//     }
//     ThreadGraphicInfo *info = gProcGraphicInfoMap[procName];
//     int64_t sumMem = info->glMem + info->vkMem + info->vkMemMVK;
//     int64_t sumCount = info->glTextures + info->glBuffers + info->vkMemories + info->vkImages + info->vkImageViews + info->vkBuffers + info->vkBufferViews;
//     if (sumMem == 0 && sumCount == 0) {
//         return true;
//     }
//     return false;
// }

inline void eraseProcGraphicInfo(std::string procName) {
    if (gProcGraphicInfoMap.count(procName) == 0) {
        return;
    }
    ThreadGraphicInfo *info = gProcGraphicInfoMap[procName];
    gProcGraphicInfoMap.erase(procName);
    delete info;
}

inline ThreadGraphicInfo *getProcGraphicInfo(std::string procName) {
    if (gProcGraphicInfoMap.count(procName) == 0) {
        return nullptr;
    }
    return gProcGraphicInfoMap[procName];
}

void addThreadGraphicInfo(uint32_t guestTid, int64_t hostTid, std::string procName) {
    if (gtop_level < 1) return;
    lock();

    ThreadGraphicInfo *info = nullptr;

    if (hostTid == 0) {
        hostTid = getCurrentHostTid();
    }

    info = new ThreadGraphicInfo();
    info->hostTid = hostTid;
    info->guestTid = guestTid;
    info->guestProcName = procName;

    gThreadGraphicInfoMap.insert({hostTid, info});

    ThreadGraphicInfo *procInfo = getProcGraphicInfo(procName);
    if (!procInfo) {
        addProcGraphicInfo(procName);
        procInfo = getProcGraphicInfo(procName);
    }

    procInfo->threadCount++;
    procInfo->hostTidSet.insert(hostTid);
    INFO("guestProcName: %s, threadCount: %d, addThreadGraphicInfo\n", procName.c_str(), procInfo->threadCount);

    unlock();
}

bool canEraseThreadGraphicInfo(ThreadGraphicInfo *tgi) {
    if (!tgi) {
        ERR("%s:%d, ThreadGraphicInfo is null\n", __func__, __LINE__);
        return false;
    }

    int64_t sumCount = tgi->gtopCount[GTOP_VK_MEMORY] + tgi->gtopCount[GTOP_VK_IMAGE] + tgi->gtopCount[GTOP_VK_IMAGE_VIEW] + tgi->gtopCount[GTOP_VK_BUFFER] + tgi->gtopCount[GTOP_VK_BUFFER_VIEW] +
                    tgi->gtopCount[GTOP_VK_IMAGE_MVK] + tgi->gtopCount[GTOP_VK_IMAGE_VIEW_MVK] + tgi->gtopCount[GTOP_VK_BUFFER_MVK] + tgi->gtopCount[GTOP_VK_BUFFER_VIEW_MVK] +
                    tgi->gtopCount[GTOP_EGL_IMAGE] + tgi->gtopCount[GTOP_GL_TEXTURE] + tgi->gtopCount[GTOP_GL_BUFFER];

    if (sumCount == 0) {
        return true;
    }

    return false;
}

void eraseThreadGraphicInfo(int64_t hostTid) {
    if (gtop_level < 1) return;
    if (hostTid == 0) {
        hostTid = getCurrentHostTid();
    }
    if (gThreadGraphicInfoMap.count(hostTid) == 0) {
        ERR("%s:%d, %lu not found in gThreadGraphicInfoMap\n", __func__, __LINE__, hostTid);
        // print_stack_trace();
        return;
    }
    ThreadGraphicInfo *info = gThreadGraphicInfoMap[hostTid];
    std::string procName = info->guestProcName;

    if (!canEraseThreadGraphicInfo(info)) {
        return;
    }

    lock();
    INFO("%s:%d, guestProcName: %s, hostTid: %lld, threadCount: %d\n", __func__, __LINE__, procName.c_str(), hostTid, gProcGraphicInfoMap[procName]->threadCount);
    gThreadGraphicInfoMap.erase(hostTid);
    delete info;
    ThreadGraphicInfo *procInfo = getProcGraphicInfo(procName);
    if (!procInfo) {
        ERR("%s:%d, %s, %lu not found in gProcGraphicInfoMap\n", __func__, __LINE__, procName.c_str(), hostTid);
        unlock();
        return;
    }
    procInfo->hostTidSet.erase(hostTid);
    procInfo->threadCount--;
    if (procInfo->threadCount == 0) {
        eraseProcGraphicInfo(procName);
        INFO("%s:%d, erase proc: %s\n", __func__, __LINE__, procName.c_str());
    }
    unlock();
}

inline ThreadGraphicInfo* getThreadGraphicInfo(int64_t threadId) {
    if (gThreadGraphicInfoMap.count(threadId) == 0) {
        return nullptr;
    }
    return gThreadGraphicInfoMap[threadId];
}

inline void incGraphicItemCount(int64_t threadId, int type, int64_t count) {
    ThreadGraphicInfo* info = getThreadGraphicInfo(threadId);

    if (!info) {
        addThreadGraphicInfo(-1, threadId, "qemu");
        info = getThreadGraphicInfo(threadId);
    }

    info->gtopCount[type] += count;
}

inline void decGraphicItemCount(int64_t threadId, int type, int64_t count) {
    ThreadGraphicInfo* info = getThreadGraphicInfo(threadId);

    if (!info) {
        addThreadGraphicInfo(-1, threadId, "qemu");
        info = getThreadGraphicInfo(threadId);
    }

    info->gtopCount[type] -= count;
}

void gtopTraceGraphicResourceCreate(int64_t threadId, int type, int graphicDomain, int64_t rsDomain, int64_t rsId, int64_t sz_cnt) {
    if (type < 0 || type >= GTOP_RESOURCE_NUM_MAX) {
        ERR("%s:%d, type: %d\n", __func__, __LINE__, type);
        return;
    }
    if (gtop_level < 1) return;
    else if (gtop_level < 2) {
        if (type > GTOP_MEMORY_MVK) return;
    }

    if (threadId == 0) {
        threadId = getCurrentHostTid();
    }
    switch (type) {
        // record graphic memory info
        case GTOP_MEMORY_VK:
        case GTOP_MEMORY_GL:
        case GTOP_MEMORY_MVK:
            gVkDevice2VkDeviceMemory2SizeMap[graphicDomain][rsDomain][rsId] = {sz_cnt, threadId};
            break;
        /************************************/
        case GTOP_VK_IMAGE:
        case GTOP_VK_IMAGE_MVK:
            gVkDevice2VkImage2ThreadIdMap[graphicDomain][rsDomain][rsId] = threadId;
            break;
        case GTOP_VK_IMAGE_VIEW:
        case GTOP_VK_IMAGE_VIEW_MVK:
            gVkDevice2VkImageView2ThreadIdMap[graphicDomain][rsDomain][rsId] = threadId;
            break;
        case GTOP_VK_BUFFER:
        case GTOP_VK_BUFFER_MVK:
            gVkDevice2VkBuffer2ThreadIdMap[graphicDomain][rsDomain][rsId] = threadId;
            break;
        case GTOP_VK_BUFFER_VIEW:
        case GTOP_VK_BUFFER_VIEW_MVK:
            gVkDevice2VkBufferView2ThreadIdMap[graphicDomain][rsDomain][rsId] = threadId;
            break;

        default:
            break;
    }
    incGraphicItemCount(threadId, type, sz_cnt);
}

void gtopTraceGraphicResourceDestroy(int64_t threadId, int type, int graphicDomain, int64_t rsDomain, int64_t rsId, int64_t sz_cnt) {
    if (type < 0 || type >= GTOP_RESOURCE_NUM_MAX) {
        ERR("%s:%d, type: %d\n", __func__, __LINE__, type);
        return;
    }
    if (gtop_level < 1) return;
    else if (gtop_level < 2) {
        if (type > GTOP_MEMORY_MVK) return;
    }
    if (threadId == 0) {
        threadId = getCurrentHostTid();
    }
    switch (type) {
        case GTOP_MEMORY_VK:
        case GTOP_MEMORY_GL:
        case GTOP_MEMORY_MVK:
            if (gVkDevice2VkDeviceMemory2SizeMap[graphicDomain][rsDomain].count(rsId)) {
                int64_t createThreadId = gVkDevice2VkDeviceMemory2SizeMap[graphicDomain][rsDomain][rsId].createThreadId;
                int64_t size = gVkDevice2VkDeviceMemory2SizeMap[graphicDomain][rsDomain][rsId].size;
                gVkDevice2VkDeviceMemory2SizeMap[graphicDomain][rsDomain].erase(rsId);
                decGraphicItemCount(createThreadId, type, size);
            }
            break;
        case GTOP_VK_IMAGE:
        case GTOP_VK_IMAGE_MVK:
            if (gVkDevice2VkImage2ThreadIdMap[graphicDomain][rsDomain].count(rsId)) {
                int64_t createThreadId = gVkDevice2VkImage2ThreadIdMap[graphicDomain][rsDomain][rsId];
                gVkDevice2VkImage2ThreadIdMap[graphicDomain][rsDomain].erase(rsId);
                decGraphicItemCount(createThreadId, type, sz_cnt);
            }
            break;
        case GTOP_VK_IMAGE_VIEW:
        case GTOP_VK_IMAGE_VIEW_MVK:
            if (gVkDevice2VkImageView2ThreadIdMap[graphicDomain][rsDomain].count(rsId)) {
                int64_t createThreadId = gVkDevice2VkImageView2ThreadIdMap[graphicDomain][rsDomain][rsId];
                gVkDevice2VkImageView2ThreadIdMap[graphicDomain][rsDomain].erase(rsId);
                decGraphicItemCount(createThreadId, type, sz_cnt);
            }
            break;
        case GTOP_VK_BUFFER:
        case GTOP_VK_BUFFER_MVK:
            if (gVkDevice2VkBuffer2ThreadIdMap[graphicDomain][rsDomain].count(rsId)) {
                int64_t createThreadId = gVkDevice2VkBuffer2ThreadIdMap[graphicDomain][rsDomain][rsId];
                gVkDevice2VkBuffer2ThreadIdMap[graphicDomain][rsDomain].erase(rsId);
                decGraphicItemCount(createThreadId, type, sz_cnt);
            }
            break;
        case GTOP_VK_BUFFER_VIEW:
        case GTOP_VK_BUFFER_VIEW_MVK:
            if (gVkDevice2VkBufferView2ThreadIdMap[graphicDomain][rsDomain].count(rsId)) {
                int64_t createThreadId = gVkDevice2VkBufferView2ThreadIdMap[graphicDomain][rsDomain][rsId];
                gVkDevice2VkBufferView2ThreadIdMap[graphicDomain][rsDomain].erase(rsId);
                decGraphicItemCount(createThreadId, type, sz_cnt);
            }
            break;
        default:
            decGraphicItemCount(threadId, type, sz_cnt);
            break;
    }
}

inline void initGraphicInfoBuf() {
    gtopDataBuf = (char *)malloc(GTOP_DATA_BUF_SIZE);
    // angleDataBuf = (char *)malloc(GTOP_DATA_BUF_SIZE);
    // mvkDataBuf = (char *)malloc(GTOP_DATA_BUF_SIZE);
}

void registerGtopCallback() {
    if (getGtopLevel() < 1) return;
    int gtop_hook_domain = getGtopHookDomain();
#ifdef _WIN32
    HMODULE handle;
#else
    void *handle;
#endif
    void *sym;
    PFN_vkGetThreadMemoryInfoMVK vkGetThreadMemoryInfoMVK = nullptr;
    PFN_glGetThreadMemoryInfo glGetThreadMemoryInfo = nullptr;
    PFN_gtopTraceGraphicResourceCreate func_gtopTraceGraphicResourceCreate = &gtopTraceGraphicResourceCreate;
    PFN_gtopTraceGraphicResourceDestroy func_gtopTraceGraphicResourceDestroy = &gtopTraceGraphicResourceDestroy;

#if defined(__APPLE__)
    if (gtop_hook_domain & GTOP_DOMAIN_MVK_VK) {
        handle = dlopen("libvulkan.dylib", RTLD_LAZY);
        if (!handle) {
            ERR("%s:%d, dlopen libvulkan.dylib failed\n", __func__, __LINE__);
        } else {
            INFO("%s:%d, dlopen libvulkan.dylib successfully\n", __func__,
                 __LINE__);
            sym = dlsym(handle, "vkGetThreadMemoryInfoMVK");
            if (!sym) {
                ERR("%s:%d, dlsym vkGetThreadMemoryInfoMVK failed\n", __func__,
                    __LINE__);
            } else {
                vkGetThreadMemoryInfoMVK =
                        (android::base::PFN_vkGetThreadMemoryInfoMVK)sym;
                INFO("%s:%d, dlsym vkGetThreadMemoryInfoMVK successfully\n",
                     __func__, __LINE__);
                INFO("angle gtopTraceGraphicResourceCreate: %p, "
                     "gtopTraceGraphicResourceDestroy: %p\n",
                     func_gtopTraceGraphicResourceCreate,
                     func_gtopTraceGraphicResourceDestroy);
                vkGetThreadMemoryInfoMVK(func_gtopTraceGraphicResourceCreate,
                                         func_gtopTraceGraphicResourceDestroy);
            }
        }
    }
#endif

    if (gtop_hook_domain & GTOP_DOMAIN_ANGLE_VK) {
#if defined(__APPLE__)
        handle = dlopen("libGLESv2.dylib", RTLD_NOW);
#elif defined(__linux__)
        handle = dlopen("libGLESv2.so", RTLD_NOW);
#elif defined(_WIN32)
        handle = LoadLibraryA("libGLESv2.dll");
#endif

        if (!handle) {
            ERR("%s:%d, dlopen libGLESv2 failed\n", __func__, __LINE__);
        } else {
            INFO("%s:%d, dlopen libGLESv2 successfully\n", __func__, __LINE__);

#ifdef _WIN32
            sym = GetProcAddress(handle, "glGetThreadMemoryInfo");
#else
            sym = dlsym(handle, "glGetThreadMemoryInfo");
#endif

            if (!sym) {
                ERR("%s:%d, dlsym glGetThreadMemoryInfo failed\n", __func__,
                    __LINE__);
            } else {
                glGetThreadMemoryInfo =
                        (android::base::PFN_glGetThreadMemoryInfo)sym;
                INFO("%s:%d, dlsym glGetThreadMemoryInfo successfully\n",
                     __func__, __LINE__);
                INFO("angle gtopTraceGraphicResourceCreate: %p, "
                     "gtopTraceGraphicResourceDestroy: %p\n",
                     func_gtopTraceGraphicResourceCreate,
                     func_gtopTraceGraphicResourceDestroy);
                glGetThreadMemoryInfo(func_gtopTraceGraphicResourceCreate,
                                      func_gtopTraceGraphicResourceDestroy);
            }
        }
    }
}

inline bool ensureInitialized() {
    static bool initialized = false;
    if (!initialized) {

        initGraphicInfoBuf();

        initialized = true;
    }
    return initialized;
}

void resetProcGraphicInfo_locked(ThreadGraphicInfo *pgi) {
    if (!pgi) {
        fprintf(stderr, "%s, pgi is null\n", __func__);
        return;
    }
    for (int i = 0; i < GTOP_RESOURCE_NUM_MAX; i++) {
        pgi->gtopCount[i] = 0;
    }
}

void updateProcGraphicInfo(std::string procName) {
    if (!gProcGraphicInfoMap.count(procName)) {
        ERR("%s:%d, procName: %s is not exist\n", __func__, __LINE__, procName.c_str());
        return;
    }
    lock();
    ThreadGraphicInfo *pgi = getProcGraphicInfo(procName);

    resetProcGraphicInfo_locked(pgi);
    for (int64_t hostTid: pgi->hostTidSet) {
        ThreadGraphicInfo *tgi = getThreadGraphicInfo(hostTid);
        if (!tgi) {
            ERR("%s:%d, hostTid: %lu is not exist, procName: %s\n", __func__, __LINE__, hostTid, procName.c_str());
            continue;
        }

        for (int i = 0; i < GTOP_RESOURCE_NUM_MAX; i++) {
            pgi->gtopCount[i] += tgi->gtopCount[i];
        }
    }
    unlock();
}

void updateTotalGraphicInfo() {
    lock();
    resetProcGraphicInfo_locked(&totalInfo);
    for (auto& entry : gProcGraphicInfoMap) {
        totalInfo.hostTidSet.insert(entry.second->hostTidSet.begin(), entry.second->hostTidSet.end());
        for (int i = 0; i < GTOP_RESOURCE_NUM_MAX; i++) {
            totalInfo.gtopCount[i] += entry.second->gtopCount[i];
        }
    }
    totalInfo.threadCount = totalInfo.hostTidSet.size();
    unlock();
}

// void sweepDeadThreads() {
//     for (auto& entry : gThreadGraphicInfoMap) {
//         if (!isThreadAlive(entry.first)) {
//             eraseThreadGraphicInfo(entry.first);
//         }
//     }
// }
char *commonHeaderName = "Total/Proc/Thread                                           ""      Gmem   GmemMVK    GmemVK    GmemGL";
char *commonFormat = "%-60.60s%10d%10d%10d%10d";
char *qemuGraphicResourceHeaderName = "     vkImg    vkImgV     vkBuf    vkBufV    eglImg     glTex     glBuf";
char *qemuGraphicResourceFormat = "%10d%10d%10d%10d%10d%10d%10d";
char *decodeGraphicResourceHeaderName = "  vkImgDec vkImgVDec  vkBufDec vkBufVDec  glTexDec  glBufDec";
char *decodeGraphicResourceFormat = "%10d%10d%10d%10d%10d%10d";
char *mvkGraphicResourceHeaderName = "  vkImgMVK vkImgVMVK  vkBufMVK vkBufVMVK";
char *mvkGraphicResourceFormat = "%10d%10d%10d%10d";

void packHeader(char *buf, int maxSize, int qemu, int angle, int mvk, int decode) {
    int idx = strlen(buf);
    snprintf(buf + idx, maxSize - idx, "%s", commonHeaderName);

    if(mvk) {
        idx = strlen(buf);
        snprintf(buf + idx, maxSize - idx, "%s", mvkGraphicResourceHeaderName);
    }
    if(qemu) {
        idx = strlen(buf);
        snprintf(buf + idx, maxSize - idx, "%s", qemuGraphicResourceHeaderName);
    }
    if(decode) {
        idx = strlen(buf);
        snprintf(buf + idx, maxSize - idx, "%s", decodeGraphicResourceHeaderName);
    }
    idx = strlen(buf);
    snprintf(buf + idx, maxSize - idx, "\n");
}

void packThreadGraphicInfo(char *buf, int maxSize, ThreadGraphicInfo *tgi, int qemu, int angle, int mvk, int decode) {
    int idx = strlen(buf);
    if (tgi->guestProcName == "Total") {
        snprintf(buf + idx, maxSize - idx, "%-57.57s%6d|%6d%10d%10d%10d", tgi->guestProcName.c_str(), B2M(getQemuGpuMem()), B2M(tgi->gtopCount[GTOP_MEMORY_VK] + tgi->gtopCount[GTOP_MEMORY_GL]),
                B2M(tgi->gtopCount[GTOP_MEMORY_MVK]), B2M(tgi->gtopCount[GTOP_MEMORY_VK]), B2M(tgi->gtopCount[GTOP_MEMORY_GL]));
    } else {
        snprintf(buf + idx, maxSize - idx, commonFormat, tgi->guestProcName.c_str(), B2M(tgi->gtopCount[GTOP_MEMORY_VK] + tgi->gtopCount[GTOP_MEMORY_GL]),
                B2M(tgi->gtopCount[GTOP_MEMORY_MVK]), B2M(tgi->gtopCount[GTOP_MEMORY_VK]), B2M(tgi->gtopCount[GTOP_MEMORY_GL]));
    }
    if (mvk) {
        idx = strlen(buf);
        snprintf(buf + idx, maxSize - idx, mvkGraphicResourceFormat,
            tgi->gtopCount[GTOP_VK_IMAGE_MVK], tgi->gtopCount[GTOP_VK_IMAGE_VIEW_MVK], tgi->gtopCount[GTOP_VK_BUFFER_MVK], tgi->gtopCount[GTOP_VK_BUFFER_VIEW_MVK]);
    }
    if (qemu) {
        idx = strlen(buf);
        snprintf(buf + idx, maxSize - idx, qemuGraphicResourceFormat,
            tgi->gtopCount[GTOP_VK_IMAGE], tgi->gtopCount[GTOP_VK_IMAGE_VIEW], tgi->gtopCount[GTOP_VK_BUFFER], tgi->gtopCount[GTOP_VK_BUFFER_VIEW],
            tgi->gtopCount[GTOP_EGL_IMAGE], tgi->gtopCount[GTOP_GL_TEXTURE], tgi->gtopCount[GTOP_GL_BUFFER]);
    }
    if (decode) {
        idx = strlen(buf);
        snprintf(buf + idx, maxSize - idx, decodeGraphicResourceFormat,
            tgi->gtopCount[GTOP_VK_IMAGE_DECODE], tgi->gtopCount[GTOP_VK_IMAGE_VIEW_DECODE], tgi->gtopCount[GTOP_VK_BUFFER_DECODE], tgi->gtopCount[GTOP_VK_BUFFER_VIEW_DECODE],
            tgi->gtopCount[GTOP_GL_TEXTURE_DECODE], tgi->gtopCount[GTOP_GL_BUFFER_DECODE]);
    }
    idx = strlen(buf);
    snprintf(buf + idx, maxSize - idx, "\n");
}

char* getAllThreadGraphicData(int thread, int qemu, int angle, int mvk, int decode) {
    ensureInitialized();

    // sweepDeadThreads();

    // update graphic info
    for (auto& entry : gProcGraphicInfoMap) {
        updateProcGraphicInfo(entry.first);
    }

    updateTotalGraphicInfo();


    std::vector<ThreadGraphicInfo*> sortedProcEntries;
    for (const auto& entry : gProcGraphicInfoMap) {
        sortedProcEntries.push_back(entry.second);
    }

    // sort by Gmem、MemVK、MemGL、MemMVK、VKImage、GLTexture
    std::sort(sortedProcEntries.begin(), sortedProcEntries.end(),
        [](const auto& a, const auto& b) {
            // return a.gmem > b.gmem;
            if ((a->gtopCount[GTOP_MEMORY_VK] + a->gtopCount[GTOP_MEMORY_GL]) != (b->gtopCount[GTOP_MEMORY_VK] + b->gtopCount[GTOP_MEMORY_GL])) {
                return a->gtopCount[GTOP_MEMORY_VK] + a->gtopCount[GTOP_MEMORY_GL] > b->gtopCount[GTOP_MEMORY_VK] + b->gtopCount[GTOP_MEMORY_GL];
            } else if (a->gtopCount[GTOP_MEMORY_MVK] != b->gtopCount[GTOP_MEMORY_MVK]) {
                return a->gtopCount[GTOP_MEMORY_MVK] > b->gtopCount[GTOP_MEMORY_MVK];
            } else if (a->gtopCount[GTOP_MEMORY_VK] != b->gtopCount[GTOP_MEMORY_VK]) {
                return a->gtopCount[GTOP_MEMORY_VK] > b->gtopCount[GTOP_MEMORY_VK];
            } else if (a->gtopCount[GTOP_MEMORY_GL] != b->gtopCount[GTOP_MEMORY_GL]) {
                return a->gtopCount[GTOP_MEMORY_GL] > b->gtopCount[GTOP_MEMORY_GL];
            } else if (a->gtopCount[GTOP_VK_IMAGE] != b->gtopCount[GTOP_VK_IMAGE]) {
                return a->gtopCount[GTOP_VK_IMAGE] > b->gtopCount[GTOP_VK_IMAGE];
            } else if (a->gtopCount[GTOP_GL_TEXTURE] != b->gtopCount[GTOP_GL_TEXTURE]) {
                return a->gtopCount[GTOP_GL_TEXTURE] > b->gtopCount[GTOP_GL_TEXTURE];
            } 
            return a->guestProcName < b->guestProcName;
        }
    );

    // prepare graphic data
    memset(gtopDataBuf, 0, GTOP_DATA_BUF_SIZE);
    packHeader(gtopDataBuf, GTOP_DATA_BUF_SIZE, qemu, angle, mvk, decode);
    packThreadGraphicInfo(gtopDataBuf, GTOP_DATA_BUF_SIZE, &totalInfo, qemu, angle, mvk, decode);
    for (auto& tgi : sortedProcEntries) {
        packThreadGraphicInfo(gtopDataBuf, GTOP_DATA_BUF_SIZE, tgi, qemu, angle, mvk, decode);
    }
    return gtopDataBuf;
}

} // namespace base
} // namespace android

extern "C" {
    char* gtop_get_graphic_data(int thread, int qemu, int angle, int mvk, int decode) {
        char *buf = android::base::getAllThreadGraphicData(thread, qemu, angle, mvk, decode);
        return buf;
    }
}