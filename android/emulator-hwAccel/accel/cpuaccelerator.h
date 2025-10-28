#ifndef CPUACCELERATOR_H
#define CPUACCELERATOR_H

#include "cpu_accelerator.h"
#include <string>
#include <utility>
#include <stdlib.h>

/*
Android模拟器支持的CPU仿真加速技术列表。CPU_ACCELERATOR_NONE表示此机器不支持加速。
CPU_ACCELER_KVM是指Linux KVM，它需要安装特定的驱动程序，并且当前用户可以正确访问/dev/KVM。
CPU_ACCELERATOR_HAX是指英特尔的硬件加速执行，可以安装在运行英特尔处理器的Windows和OS X计算机上。
CPU_ACCELERATOR_HVF是指苹果的管理程序框架，它需要运行OS X 10.10+的英特尔Mac。
CPU_ACCELERATOR_WHPX是指Windows管理程序平台。
*/
enum CpuAccelerator {
    CPU_ACCELERATOR_NONE = 0,
    CPU_ACCELERATOR_KVM,
    CPU_ACCELERATOR_HAX,
    CPU_ACCELERATOR_HVF,
    CPU_ACCELERATOR_WHPX,
    CPU_ACCELERATOR_AEHD,
    CPU_ACCELERATOR_MAX,
};


// Returns whether or not the CPU supports all modern x86
// virtualization features, so that we don't have to
// use SMP = 1.
bool hasModernX86VirtualizationFeatures();

// Return the CPU accelerator technology usable on the current machine.
// This only returns a non-CPU_ACCELERATOR_NONE if corresponding accelerator
// can be used properly. Otherwise it will return CPU_ACCELERATOR_NONE.
CpuAccelerator  GetCurrentCpuAccelerator();
void ResetCurrentCpuAccelerator(CpuAccelerator accel);

// Returns whether or not the accelerator |type| is suppored
// on the current system.
bool GetCurrentAcceleratorSupport(CpuAccelerator type);

// Return an ASCII string describing the state of the current CPU
// acceleration on this machine. If GetCurrentCpuAccelerator() returns
// CPU_ACCELERATOR_NONE this will contain a small explanation why
// the accelerator cannot be used.
std::string GetCurrentCpuAcceleratorStatus();

// Return the version for the CPU accelerator technology usable
// on the current machine.
std::string GetCurrentCpuAcceleratorVersion();

// Convert CpuAccelerator to string type
std::string CpuAcceleratorToString(CpuAccelerator type);

// Return an status code describing the state of the current CPU
// acceleration on this machine. If GetCurrentCpuAccelerator() returns
// CPU_ACCELERATOR_NONE this will contain a small explanation why
// the accelerator cannot be used.
AndroidCpuAcceleration GetCurrentCpuAcceleratorStatusCode();

// For unit testing/debugging purpose only, must be called before
// GetCurrentCpuAccelerator().
void SetCurrentCpuAcceleratorForTesting(CpuAccelerator accel,
                                        AndroidCpuAcceleration status_code,
                                        const char* status);

// Returns the Hyper-V configuration of the current system
// and a short message describing it.
std::pair<AndroidHyperVStatus, std::string> GetHyperVStatus();

// Returns a set of AndroidCpuInfoFlags describing the CPU capabilities
// (and a text explanation as well)
std::pair<AndroidCpuInfoFlags, std::string> GetCpuInfo();

#endif // CPUACCELERATOR_H
