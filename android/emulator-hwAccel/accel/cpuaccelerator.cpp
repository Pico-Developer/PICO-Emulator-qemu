#include "cpuaccelerator.h"
#include "cpu_accelerator.h"
#include "x86_cpuid.h"
#include "stringformat.h"
#include "win32utils.h"
#include "logger.h"

#include <array>
#include <string_view>
#include <WinHvEmulation.h>
#include <WinHvPlatform.h>
#include <Windows.h>

#define HAVE_WHPX 1
#define HAVE_AEHD 1

// Technically, we need  rdmsr to detect ept/ug support,
// but that instruction is only available
// as root. So just say yes if the processor has features that were
// only introduced the same time as the feature.
// EPT: popcnt
// UG: aes + pclmulqsq

bool hasModernX86VirtualizationFeatures() {
    uint32_t cpuid_functionl_ecx;
    android_get_x86_cpuid(1, 0, nullptr, nullptr, &cpuid_functionl_ecx, nullptr);

    uint32_t popcnt_support = 1 << 23;
    uint32_t aes_support = 1 << 25;
    uint32_t pclmulqsq_support = 1 << 1;


    bool eptSupport = cpuid_functionl_ecx & popcnt_support;
    bool ugSupport = (cpuid_functionl_ecx & aes_support) &&
                     (cpuid_functionl_ecx & pclmulqsq_support);

    return eptSupport && ugSupport;
}

struct GlobalState {
    bool probed;
    CpuAccelerator accel;
    char status[256];
    char version[256];
    AndroidCpuAcceleration status_code;
    std::array<bool, CPU_ACCELERATOR_MAX> supported_accelerators;
};

GlobalState gGlobals = {false, CPU_ACCELERATOR_NONE,
                        {'\0'}, {'\0'}, ANDROID_CPU_ACCELERATION_ERROR,
                        {}};

static AndroidCpuAcceleration ProbeWHPX(std::string* status) {
    HRESULT hr;
    WHV_CAPABILITY whpx_cap;
    UINT32 whpx_cap_size;
    bool acc_available = true;
    HMODULE hWinHvPlatform;

    typedef HRESULT(WINAPI * WHvGetCapability_t)(WHV_CAPABILITY_CODE, VOID*, UINT32, UINT32*);
    dprint("Checking whether Windows Hypervisor Platform (WHPX) is available.\n");

    hWinHvPlatform = LoadLibraryW(L"WinHvPlatform.dll");
    if (hWinHvPlatform) {
        dprint("WinHvPlatform.dll found. Looking for WHvGetCapability...\n");
        WHvGetCapability_t f_WHvGetCapability =
            (WHvGetCapability_t)GetProcAddress(hWinHvPlatform, "WHvGetCapability");

        if (f_WHvGetCapability) {
            dprint("WHvGetCapability found. Querying WHPX capabilities...\n");
            hr = f_WHvGetCapability(WHvCapabilityCodeHypervisorPresent,
                                    &whpx_cap, sizeof(whpx_cap),
                                    &whpx_cap_size);
            if (FAILED(hr) || !whpx_cap.HypervisorPresent) {
                dprint(
                    "WHvGetCapability failed. hr=0x%08lx whpx_cap.HypervisorPresent? %d\n",
                    hr, whpx_cap.HypervisorPresent);
                StringAppendFormat(status, "WHPX: No accelerator found, hr=%08lx.", hr);
                acc_available = false;
            }
        } else {
            dprint("Could not load library function 'WHvGetCapability'.\n");
            status->assign("Could not load library function 'WHvGetCapability'.");
            acc_available = false;
        }
    } else {
        dprint("Could not load library WinHvPlatform.dll\n");
        status->assign("Could not load library 'WinHvPlatform.dll'.");
        acc_available = false;
    }

    if (hWinHvPlatform)
        FreeLibrary(hWinHvPlatform);


    if (!acc_available) {
        dprint("WHPX is either not available or not installed.\n");
        return ANDROID_CPU_ACCELERATION_ACCEL_NOT_INSTALLED;
    }

    return ANDROID_CPU_ACCELERATION_READY;
}

CpuAccelerator GetCurrentCpuAccelerator(){
    dprint("enter GetCurrentCpuAccelerator\n");
    GlobalState* g = &gGlobals;
    if(g->probed) {
        dprint("GetCurrentCpuAccelerator end return %d\n", g->accel);
        return g->accel;
    }

    g->supported_accelerators = {};
    std::string status;
    AndroidCpuAcceleration status_code = ANDROID_CPU_ACCELERATION_ERROR;
    if(!hasModernX86VirtualizationFeatures()) {
        dprint("Warning: Quick Boot / Snapshots not supported on this machine. "
               "A CPU wht EPT + UG features is currently needed."
               "We will address this in a future release.\n");
    }

    auto ver = Win32Utils::getWindowsVersion();
    char version_str[32];
    snprintf(version_str, sizeof(version_str), "%lu.%lu.%lu",
             ver.dwMajorVersion, ver.dwMinorVersion, ver.dwBuildNumber);
    snprintf(g->version, sizeof(g->version), "%s", version_str);

    dprint("GetCurrentCpuAccelerator get windows version is %s\n", g->version);

    auto hvStatus = GetHyperVStatus();
    if(hvStatus.first == ANDROID_HYPERV_RUNNING) {
        status_code = ANDROID_CPU_ACCELERATION_HYPERV_ENABLED;
        // WHPX has been supported starting from Windows 10 version 1709
        // (released in October 2017, also known as the "Fall Creators Update").
        // Windows 10 version number 17134 corresponds to Windows 10 version 1803,
        // which is also known as the "Spring Creators Update" (Windows 10 April 2018 Update).
        // This version was released on April 30, 2018.
        if(ver.dwMajorVersion >= 10 && ver.dwBuildNumber >= 17134) {
            status_code = ProbeWHPX(&status);
            dprint("get current cpu accel probe whpx status code is:%d", status_code);
            if(status_code == ANDROID_CPU_ACCELERATION_READY) {
                g->accel = CPU_ACCELERATOR_WHPX;
                g->supported_accelerators[CPU_ACCELERATOR_WHPX] = true;
            } else {
                status = "Hyper-V detected and Windows Hypervisor Platform "
                         "is available. "
                         "Please ensure both the \"Hyper-V\" and \"Windows "
                         "Hypervisor Platform\""
                         "featrues endabled in \"Turn Windows featrues on or off\".";
                dprint("GetCurrentCpuAccelerator tip user ensure Hyper-V and "
                       "Windows Hypervisor Platform enabled\n");
            }
        } else {
            status = "Hyper-V detected and Windows Hypervisor Platform is not available. "
                     "Please either disable Hyper-V or upgrade to Windows 10 1803 or later. "
                     "To disable Hyper-V, start a command prompt as Administrator, run "
                     "'bcdedit /set hypervisorlaunchtype off', reboot. "
                     "If upgrading OS to Windows 10 1803 or later, please ensure both "
                     "the \"Hyper-V\" and \"Windows Hypervisor Platform\" features enabled "
                     "in \"Turn Windows features on or off\".";
            dprint("GetCurrentCpuAccelerator tip user to update os version\n");
            status_code = ANDROID_CPU_ACCELERATION_WINDOWS_LOW;
        }
    } else {
        bool isVcpu = android_get_x86_cpuid_is_vcpu();
        if(isVcpu) {
            dprint("GetCurrentCpuAccelerator hyper-v not running, currrent cpu is vcpu");
        } else {
            //                        intel vtx                           amd  svm
            bool supportVtx = android_get_x86_cpuid_vmx_support()
                                || android_get_x86_cpuid_svm_support();
            bool biosVtxEnabled = Win32Utils::biosVtxEnabled();
            dprint("GetCurrentCpuAccelerator hyper-v not running, "
                   "currrent cpu not vcpu, cpu support vtx:%d, bios vtx enabled:%d",
                   supportVtx, biosVtxEnabled);
            if(!supportVtx) {
                dprint("GetCurrentCpuAccelerator hyper-v not running, "
                       "because cpu not supported vtx\n");
                status_code = ANDROID_CPU_ACCELERATION_NO_CPU_SUPPORT;
            } else if(!biosVtxEnabled) {
                dprint("GetCurrentCpuAccelerator hyper-v not running, "
                       "because bios not open vtx\n");
                status_code = ANDROID_CPU_ACCELERATION_BIOS_VTX_DISABLE;
            }
        }
    }

    g->probed = true;
    g->status_code = status_code;
    return g->accel;
}

void ResetCurrentCpuAccelerator(CpuAccelerator accel)
{
    GlobalState* g = &gGlobals;
    g->accel =accel;
}

bool GetCurrentAcceleratorSupport(CpuAccelerator type)
{
    GlobalState* g = &gGlobals;
    if(!g->probed){
        GetCurrentCpuAccelerator();
    }

    return g->supported_accelerators[type];
}

std::string GetCurrentCpuAcceleratorStatus()
{
    GlobalState* g = &gGlobals;
    if(!g->probed){
        GetCurrentCpuAccelerator();
    }
    return std::string(g->status);
}

std::string GetCurrentCpuAcceleratorVersion()
{
    GlobalState* g = &gGlobals;
    if(!g->probed){
        GetCurrentCpuAccelerator();
    }
    return g->version;
}

std::string CpuAcceleratorToString(CpuAccelerator type)
{
    switch (type) {
    case CPU_ACCELERATOR_KVM:
        return "KVM";
    case CPU_ACCELERATOR_HAX:
        return "HAXM";
    case CPU_ACCELERATOR_HVF:
        return "HVF";
    case CPU_ACCELERATOR_WHPX:
        return "WHPX";
    case CPU_ACCELERATOR_AEHD:
        return "aehd";
    case CPU_ACCELERATOR_NONE:
    case CPU_ACCELERATOR_MAX:
        return "";
    }
    return "";
}

AndroidCpuAcceleration GetCurrentCpuAcceleratorStatusCode()
{
    dprint("enter GetCurrentCpuAcceleratorStatusCode\n");
    GlobalState* g = &gGlobals;
    if(!g->probed){
        dprint("enter GetCurrentCpuAcceleratorStatusCode "
               "invoke GetCurrentCpuAccelerator\n");
        GetCurrentCpuAccelerator();
    }

    dprint("enter GetCurrentCpuAcceleratorStatusCode return  %d\n",
           g->status_code);
    return g->status_code;
}

std::pair<AndroidHyperVStatus, std::string> GetHyperVStatus()
{
    dprint("enter GetHyperVStatus, invoke get vmhost vendor id\n");
    char vendor_id[16];
    android_get_x86_cpuid_vmhost_vendor_id(vendor_id, sizeof (vendor_id));

    const auto vmType = android_get_x86_cpuid_vendor_vmhost_type(vendor_id);
    dprint("GetHyperVStatus get vendor vmhost type return vmType is:%d\n", vmType);
    if(vmType == VENDOR_VM_HYPERV) {
        uint32_t ebx;
        android_get_x86_cpuid(0x40000003, 0, nullptr, &ebx, nullptr, nullptr);
        if(ebx & 0x1) {
            return std::make_pair(ANDROID_HYPERV_RUNNING,
                                  std::string("Hyper-V is enabled"));
        } else {
            return std::make_pair(ANDROID_HYPERV_ABSENT,
                                  std::string("Running in a guest Hyper-V VM, "
                                              "Hyper-V is not supported"));
        }
    } else if (vmType != VENDOR_VM_NOTVM) {
        if(android_get_x86_cpuid_is_vcpu()) {
            return std::make_pair(ANDROID_HYPERV_ABSENT,
                                  std::string("Running in a guest VM, "
                                              "Hyper-V is not supported"));
        }
    }

    return std::make_pair(ANDROID_HYPERV_ABSENT,
                          std::string("Hyper-V is not installed"));
}

std::pair<AndroidCpuInfoFlags, std::string> GetCpuInfo()
{
    int flags = 0;
    std::string status;

    char vendor_id[13];
    android_get_x86_cpuid_vendor_id(vendor_id, sizeof(vendor_id));
    switch (android_get_x86_cpuid_vendor_id_type(vendor_id)) {
    case VENDOR_ID_AMD:
        flags |= ANDROID_CPU_INFO_AMD;
        status += "AMD CPU\n";
        if (android_get_x86_cpuid_svm_support()) {
            flags |= ANDROID_CPU_INFO_VIRT_SUPPORTED;
            status += "Virtualization is supported\n";
        }
        break;
    case VENDOR_ID_INTEL:
        flags |= ANDROID_CPU_INFO_INTEL;
        status += "Intel CPU\n";
        if (android_get_x86_cpuid_vmx_support()) {
            flags |= ANDROID_CPU_INFO_VIRT_SUPPORTED;
            status += "Virtualization is supported\n";
        }
        break;
    default:

        flags |= ANDROID_CPU_INFO_OTHER;
        status += "Other CPU: ";
        status += vendor_id;
        status += '\n';
        break;
    }

    if (android_get_x86_cpuid_is_vcpu()) {
        if (android_get_x86_cpuid_hyperv_root()) {
            status += "Hyper-V Root Partition\n";
        } else {
            status += "Inside a VM\n";
            flags |= ANDROID_CPU_INFO_VM;
        }
    } else {
        status += "Bare metal\n";
    }


    const int osBitness = 64;
    bool cap = android_get_x86_cpuid_is_64bit_capable();
    const bool is64BitCapable = (osBitness == 64 || cap);
    if (is64BitCapable) {
        if (osBitness == 32) {
            flags |= ANDROID_CPU_INFO_64_BIT_32_BIT_OS;
            status += "64-bit CPU, 32-bit OS\n";
        } else {
            flags |= ANDROID_CPU_INFO_64_BIT;
            status += "64-bit CPU\n";
        }
    } else {
        flags |= ANDROID_CPU_INFO_32_BIT;
        status += "32-bit CPU\n";
    }

    return std::make_pair(static_cast<AndroidCpuInfoFlags>(flags), status);
}
