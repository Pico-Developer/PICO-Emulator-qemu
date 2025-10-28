#include "cpu_accelerator.h"
#include "cpuaccelerator.h"

extern "C" {
    bool androidCpuAcceleration_hasModernX86VirtualizationFeatures() {
        return hasModernX86VirtualizationFeatures();
    }

    AndroidCpuAcceleration androidCpuAcceleration_getStatus(char** status_p) {
        AndroidCpuAcceleration result = GetCurrentCpuAcceleratorStatusCode();

        if (status_p) {
            *status_p = _strdup(GetCurrentCpuAcceleratorStatus().c_str());
        }
        return result;
    }

    AndroidCpuAccelerator androidCpuAcceleration_getAccelerator() {
        return (AndroidCpuAccelerator)GetCurrentCpuAccelerator();
    }

    bool androidCpuAcceleration_isAcceleratorSupported(AndroidCpuAccelerator type) {
        return GetCurrentAcceleratorSupport((CpuAccelerator)type);
    }

    void androidCpuAcceleration_resetCpuAccelerator(AndroidCpuAccelerator type) {
        ResetCurrentCpuAccelerator((CpuAccelerator)type);
    }
}
