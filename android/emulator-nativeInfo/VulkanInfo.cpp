#include "VulkanInfo.h"

#include "vulkan_gfxstream_structure_type.h"

#include "VulkanDispatch.h"

#include "aemu/base/ArraySize.h"
#include "aemu/base/GLObjectCounter.h"
#include "aemu/base/files/PathUtils.h"
#include "android/base/system/System.h"
#include "android/base/testing/TestSystem.h"
#include "emugl/common/feature_control.h"

#include "host-common/misc.h"
#include "host-common/opengl/misc.h"

#include <sstream>
#include <string>
#include <vulkan/vulkan.h>

#ifdef _WIN32
#include <windows.h>
#include "aemu/base/system/Win32UnicodeString.h"
using android::base::Win32UnicodeString;
#else
#include <dlfcn.h>
#endif

using android::base::arraySize;
using android::base::pj;
using android::base::TestSystem;

static std::string libDir()
{
    return pj({TestSystem::getProgramDirectoryFromPlatform(),
                    "lib64", "gles_angle"
            });
}

static std::string testIcdFilename() {
    return pj(libDir(),
#ifdef _WIN32
        // Windows uses mock Vulkan ICD.
        "VkICD_mock_icd.json"
#else
        "vk_swiftshader_icd.json"
#endif
    );
}

static void* dlOpenFuncForTesting() {
#ifdef _WIN32
    const Win32UnicodeString name(
            pj(libDir(), "vulkan-1.dll"));
    return LoadLibraryW(name.c_str());
#else

#ifdef __APPLE__
    constexpr char suffix[] = ".dylib";
#else
    constexpr char suffix[] = ".so";
#endif

    std::string libName =
            std::string("libvulkan") + suffix;

    auto name = pj(libDir(), libName);
    printf("dlOpenFuncForTesting name is %s\n", name.c_str());
    return dlopen(name.c_str(), RTLD_NOW);
#endif
}

static void* dlSymFuncForTesting(void* lib, const char* sym) {
#ifdef _WIN32
    return (void*)GetProcAddress((HMODULE)lib, sym);
#else
    return dlsym(lib, sym);
#endif
}

static std::string deviceTypeToString(VkPhysicalDeviceType type) {
#define DO_ENUM_RETURN_STRING(e) \
    case e: \
        return #e; \

    switch (type) {
    DO_ENUM_RETURN_STRING(VK_PHYSICAL_DEVICE_TYPE_OTHER)
    DO_ENUM_RETURN_STRING(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
    DO_ENUM_RETURN_STRING(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
    DO_ENUM_RETURN_STRING(VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU)
    DO_ENUM_RETURN_STRING(VK_PHYSICAL_DEVICE_TYPE_CPU)
    default:
        return "Unknown";
    }
}

static std::string queueFlagsToString(VkQueueFlags queueFlags) {
    std::stringstream ss;

    if (queueFlags & VK_QUEUE_GRAPHICS_BIT) {
        ss << "VK_QUEUE_GRAPHICS_BIT | ";
    }
    if (queueFlags & VK_QUEUE_COMPUTE_BIT) {
        ss << "VK_QUEUE_COMPUTE_BIT | ";
    }
    if (queueFlags & VK_QUEUE_TRANSFER_BIT) {
        ss << "VK_QUEUE_TRANSFER_BIT | ";
    }
    if (queueFlags & VK_QUEUE_SPARSE_BINDING_BIT) {
        ss << "VK_QUEUE_SPARSE_BINDING_BIT | ";
    }
    if (queueFlags & VK_QUEUE_PROTECTED_BIT) {
        ss << "VK_QUEUE_PROTECTED_BIT";
    }

    return ss.str();
}

static void getPhysicalDevicePropertiesString(
    const VkPhysicalDeviceProperties& props, emugl::VulkanInfo* data) {

    uint16_t apiMaj = (uint16_t)(props.apiVersion >> 22);
    uint16_t apiMin = (uint16_t)(0x000003ff & (props.apiVersion >> 12));
    uint16_t apiPatch = (uint16_t)(0x000007ff & (props.apiVersion));

    emugl::VulkanInfo* info = data;
    //api version
    std::stringstream apiVersionSs;
    apiVersionSs << apiMaj << "." << apiMin << "." << apiPatch;
    info->setApiVersion(apiVersionSs.str());

    //driver version
    std::stringstream driverVersionSs;
    driverVersionSs << std::hex << props.driverVersion;
    info->setDriverVersion(driverVersionSs.str());

    //vendor id
    std::stringstream vendorSs;
    vendorSs << std::hex << props.vendorID;
    info->setVendorId(vendorSs.str());

    //device id
    std::stringstream deviceIdSs;
    deviceIdSs << std::hex << props.deviceID;
    info->setDeviceId(deviceIdSs.str());

    info->setDeviceType(deviceTypeToString(props.deviceType));
    info->setDeviceName(props.deviceName);
}

static void testInstanceCreation(const gfxstream::vk::VulkanDispatch* vk,
                                 VkInstance* instance_out) {
    VkInstanceCreateInfo instanceCreateInfo = {
        VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        0,
        0,
        nullptr,
        0,
        nullptr,
        0,
        nullptr,
    };

    VkInstance instance;

    if (vk->vkCreateInstance(&instanceCreateInfo, nullptr, &instance) ==
        VK_SUCCESS) {
        *instance_out = instance;
    } else {
        printf("=========== create instance fail\n");
    }
}

static void testDeviceCreation(const gfxstream::vk::VulkanDispatch* vk,
                               VkInstance instance,
                               VkPhysicalDevice* physDevice_out,
                               VkDevice* device_out,
                               emugl::VulkanInfo* data) {
    fprintf(stderr, "%s: call\n", __func__);

    uint32_t physicalDeviceCount;
    std::vector<VkPhysicalDevice> physicalDevices;

    if (VK_SUCCESS != vk->vkEnumeratePhysicalDevices(
                              instance, &physicalDeviceCount, nullptr)) {
        printf("vk enumerate physical devices get device count fail\n");
        return;
    }

    physicalDevices.resize(physicalDeviceCount);

    if (VK_SUCCESS != vk->vkEnumeratePhysicalDevices(instance,
                                                     &physicalDeviceCount,
                                                     physicalDevices.data())) {
        printf("vk enumerate physical devices get devices list fail\n");
        return;
    }

    // at the end of the day, we need to pick a physical device.
    // Pick one that has graphics + compute if possible, otherwise settle for a
    // device that has at least one queue family capable of graphics.
    // TODO: Pick the device that has present capability for that queue if
    // we are not running in no-window mode.

    bool bestPhysicalDeviceFound = false;
    uint32_t bestPhysicalDeviceIndex = 0;

    std::vector<uint32_t> physDevsWithBothGraphicsAndCompute;
    std::vector<uint32_t> physDevsWithGraphicsOnly;

    for (uint32_t i = 0; i < physicalDeviceCount; i++) {
        uint32_t deviceExtensionCount;
        std::vector<VkExtensionProperties> deviceExtensionProperties;
        vk->vkEnumerateDeviceExtensionProperties(
                physicalDevices[i], nullptr, &deviceExtensionCount, nullptr);

        deviceExtensionProperties.resize(deviceExtensionCount);
        vk->vkEnumerateDeviceExtensionProperties(
                physicalDevices[i], nullptr, &deviceExtensionCount,
                deviceExtensionProperties.data());

        bool hasSwapchainExtension = false;

        fprintf(stderr, "%s: check swapchain ext\n", __func__);
        for (uint32_t j = 0; j < deviceExtensionCount; j++) {
            std::string ext = deviceExtensionProperties[j].extensionName;
            if (ext == "VK_KHR_swapchain") {
                hasSwapchainExtension = true;
            }
        }

        if (!hasSwapchainExtension)
            continue;

        uint32_t queueFamilyCount;
        vk->vkGetPhysicalDeviceQueueFamilyProperties(
                physicalDevices[i], &queueFamilyCount, nullptr);

        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vk->vkGetPhysicalDeviceQueueFamilyProperties(
                physicalDevices[i], &queueFamilyCount, queueFamilies.data());

        bool hasGraphicsQueue = false;
        bool hasComputeQueue = false;

        for (uint32_t j = 0; j < queueFamilyCount; j++) {
            if (queueFamilies[j].queueCount > 0) {
                auto flags = queueFamilies[j].queueFlags;
                auto flagsAsString = queueFlagsToString(flags);

                fprintf(stderr, "%s: found %u @ family %u with caps: %s\n",
                        __func__, queueFamilies[j].queueCount, j,
                        flagsAsString.c_str());

                if ((flags & VK_QUEUE_GRAPHICS_BIT) &&
                    (flags & VK_QUEUE_COMPUTE_BIT)) {
                    hasGraphicsQueue = true;
                    hasComputeQueue = true;
                    bestPhysicalDeviceFound = true;
                    break;
                }

                if (flags & VK_QUEUE_GRAPHICS_BIT) {
                    hasGraphicsQueue = true;
                    bestPhysicalDeviceFound = true;
                }

                if (flags & VK_QUEUE_COMPUTE_BIT) {
                    hasComputeQueue = true;
                    bestPhysicalDeviceFound = true;
                }
            }
        }

        if (hasGraphicsQueue && hasComputeQueue) {
            physDevsWithBothGraphicsAndCompute.push_back(i);
            break;
        }

        if (hasGraphicsQueue) {
            physDevsWithGraphicsOnly.push_back(i);
        }
    }

    if (bestPhysicalDeviceFound == false) {
        return;
    }

    if (physDevsWithBothGraphicsAndCompute.size() > 0) {
        bestPhysicalDeviceIndex = physDevsWithBothGraphicsAndCompute[0];
    } else if (physDevsWithGraphicsOnly.size() > 0) {
        bestPhysicalDeviceIndex = physDevsWithGraphicsOnly[0];
    }

    // Now we got our device; select it
    VkPhysicalDevice bestPhysicalDevice =
            physicalDevices[bestPhysicalDeviceIndex];
    VkPhysicalDeviceProperties physicalDeviceProps;

    vk->vkGetPhysicalDeviceProperties(bestPhysicalDevice, &physicalDeviceProps);
    getPhysicalDevicePropertiesString(physicalDeviceProps, data);
    // fprintf(stderr, "device  %s\n", str.c_str());
}

static gfxstream::vk::VulkanDispatch mVk;
static VkInstance mInstance;
static VkPhysicalDevice mPhysicalDevice;
static VkDevice mDevice;

namespace emugl {

VulkanInfo::VulkanInfo()
{
#ifdef  __APPLE__
    TestSystem::setEnvironmentVariable(
    "VK_ICD_FILENAMES",
    testIcdFilename());
#endif
    gfxstream::vk::init_vulkan_dispatch_from_system_loader(
            dlOpenFuncForTesting, dlSymFuncForTesting, &mVk);

    testInstanceCreation(&mVk, &mInstance);
    testDeviceCreation(&mVk, mInstance, &mPhysicalDevice, &mDevice,
                        this);
}

VulkanInfo *VulkanInfo::getInstance()
{
    static VulkanInfo mVulkanInfo;
    return &mVulkanInfo;
}

void VulkanInfo::setApiVersion(const std::string& version)
{
    m_vulApiVersion = version;
}

void VulkanInfo::setDriverVersion(const std::string& driverVersion)
{
    m_vulDriverVersion = driverVersion;
}

void VulkanInfo::setVendorId(const std::string& vendorId)
{
    m_vulVendorId = vendorId;
}

void VulkanInfo::setDeviceId(const std::string& deviceId)
{
    m_vulDeviceId = deviceId;
}

void VulkanInfo::setDeviceType(const std::string& deviceType)
{
    m_vulDeviceType = deviceType;
}

void VulkanInfo::setDeviceName(const std::string& deviceName)
{
    m_vulDeviceName = deviceName;
}

}
