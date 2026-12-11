// Copyright 2015 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#if _WIN32
#include <windows.h>
#endif
#include "android/avd/info.h"
#include "android/emulation/control/AndroidAgentFactory.h"
#include "android/emulation/control/globals_agent.h"
#include "android/cmdline-definitions.h"

#include "host-common/multi_display_agent.h"  // for QAndroidM...
#include "host-common/vm_operations.h"        // for QAndroidV...
#include "host-common/window_agent.h"         // for QAndroidE...

#include <nlohmann/json.hpp>  // for basic_json, bas...
#include "IPInfo.h"
#include "JsonOperation.h"
#include "OpenglInfo.h"
#include "PlatformInfo.h"
#include "VulkanInfo.h"

int getIpInfo = 0;

using CommandReturn = std::pair<int, std::string>;
// using  android::emulation::injectConsoleAgents;

AndroidOptions nMockEmptyOptions{};
AndroidOptions* nMockAndroid_cmdLineOptions = &nMockEmptyOptions;
AvdInfo* nMockAndroid_avdInfo = nullptr;
AndroidHwConfig mMock_hwConfig = {0};
AvdInfoParams nMockAndroid_avdInfoParams = {0};
std::string nMockCmdlLine;
LanguageSettings nMock_languageSettings = {0};
AUserConfig* nMock_userConfig = nullptr;
bool nMockKeyCodeForwarding = false;

// /* this indicates that guest has mounted data partition */
int nMock_guest_data_partition_mounted = 0;
// /* this indicates that guest has boot completed */
bool nMock_guest_boot_completed = 0;
bool nMock_arm_snapshot_save_completed = 0;
bool nMock_host_emulator_is_headless = 0;
// /* are we using the emulator in the android mode or plain qemu? */
bool nMock_android_qemu_mode = true;
// /* are we using android-emu libraries for a minimal configuration? */
// Min config mode and fuchsia mode are equivalent, at least for now.
bool nMock_min_config_qemu_mode = false;
// /* is android-emu running Fuchsia? */
int nMock_android_snapshot_update_timer = 0;

static const QAndroidGlobalVarsAgent globalVarsAgent = {
        .avdParams = []() { return &nMockAndroid_avdInfoParams; },
        .avdInfo =
                []() {
                    // Do not access the info before it is injected!
                    return nMockAndroid_avdInfo;
                },
        .hw = []() { return &mMock_hwConfig; },
        // /* this indicates that guest has mounted data partition */
        .guest_data_partition_mounted =
                []() { return nMock_guest_data_partition_mounted; },

        // /* this indicates that guest has boot completed */
        .guest_boot_completed = []() { return nMock_guest_boot_completed; },

        .arm_snapshot_save_completed =
                []() { return nMock_arm_snapshot_save_completed; },

        .host_emulator_is_headless =
                []() { return nMock_host_emulator_is_headless; },

        // /* are we using the emulator in the android mode or plain qemu? */
        .android_qemu_mode = []() { return nMock_android_qemu_mode; },

        // /* are we using android-emu libraries for a minimal configuration? */
        .min_config_qemu_mode = []() { return nMock_min_config_qemu_mode; },

        // /* is android-emu running Fuchsia? */
        .is_fuchsia = []() { return nMock_min_config_qemu_mode; },

        .android_snapshot_update_timer =
                []() { return nMock_android_snapshot_update_timer; },
        .language = []() { return &nMock_languageSettings; },
        .use_keycode_forwarding = []() { return nMockKeyCodeForwarding; },
        .userConfig = []() { return nMock_userConfig; },
        .android_cmdLineOptions = []() { return nMockAndroid_cmdLineOptions; },
        .inject_cmdLineOptions =
                [](AndroidOptions* opts) {
                    nMockAndroid_cmdLineOptions = opts;
                },
        .has_cmdLineOptions =
                []() {
                    return globalVarsAgent.android_cmdLineOptions() != nullptr;
                },
        .android_cmdLine = []() { return (const char*)nMockCmdlLine.c_str(); },
        .inject_android_cmdLine =
                [](const char* cmdline) { nMockCmdlLine = cmdline; },
        .inject_language =
                [](char* language, char* country, char* locale) {
                    nMock_languageSettings.language = language;
                    nMock_languageSettings.country = country;
                    nMock_languageSettings.locale = locale;
                    nMock_languageSettings.changing_language_country_locale =
                            language || country || locale;
                },
        .inject_userConfig =
                [](AUserConfig* config) { nMock_userConfig = config; },
        .set_keycode_forwarding =
                [](bool enabled) { nMockKeyCodeForwarding = enabled; },
        .inject_AvdInfo = [](AvdInfo* avd) { nMockAndroid_avdInfo = avd; },

        // /* this indicates that guest has mounted data partition */
        .set_guest_data_partition_mounted =
                [](int guest_data_partition_mounted) {
                    nMock_guest_data_partition_mounted =
                            guest_data_partition_mounted;
                },

        // /* this indicates that guest has boot completed */
        .set_guest_boot_completed =
                [](bool guest_boot_completed) {
                    nMock_guest_boot_completed = guest_boot_completed;
                },

        .set_arm_snapshot_save_completed =
                [](bool arm_snapshot_save_completed) {
                    nMock_arm_snapshot_save_completed =
                            arm_snapshot_save_completed;
                },

        .set_host_emulator_is_headless =
                [](bool host_emulator_is_headless) {
                    nMock_host_emulator_is_headless = host_emulator_is_headless;
                },

        // /* are we using the emulator in the android mode or plain qemu? */
        .set_android_qemu_mode =
                [](bool android_qemu_mode) {
                    nMock_android_qemu_mode = android_qemu_mode;
                },

        // /* are we using android-emu libraries for a minimal configuration? */
        .set_min_config_qemu_mode =
                [](bool min_config_qemu_mode) {
                    nMock_min_config_qemu_mode = min_config_qemu_mode;
                },

        // /* is android-emu running Fuchsia? */
        .set_is_fuchsia =
                [](bool is_fuchsia) {
                    nMock_min_config_qemu_mode = is_fuchsia;
                },

        .set_android_snapshot_update_timer =
                [](int android_snapshot_update_timer) {
                    nMock_android_snapshot_update_timer =
                            android_snapshot_update_timer;
                }

};

extern "C" const QAndroidVmOperations* const gMockQAndroidVmOperations;
extern "C" const QAndroidEmulatorWindowAgent* const
        gMockQAndroidEmulatorWindowAgent;
extern "C" const QAndroidMultiDisplayAgent* const
        gMockQAndroidMultiDisplayAgent;

namespace android::emulation {
class MockAndroidConsoleFactory : public AndroidConsoleFactory {
public:
    const QAndroidGlobalVarsAgent* android_get_QAndroidGlobalVarsAgent()
            const override {
        return &globalVarsAgent;
    };

    const QAndroidMultiDisplayAgent* android_get_QAndroidMultiDisplayAgent()
            const override {
        return gMockQAndroidMultiDisplayAgent;
    };

    const QAndroidEmulatorWindowAgent* android_get_QAndroidEmulatorWindowAgent()
            const override {
        return gMockQAndroidEmulatorWindowAgent;
    };
};
}  // namespace android::emulation

int main(int argc, const char* const* argv) {

#if _WIN32
    //FreeConsole();
#endif

    if(argc >= 2) {
        if(std::string(argv[1]) == "--help") {
            printf("-queryIp, Adding IP  and city information\n");
            return 0;
        }
        if(std::string(argv[1]) == "-queryIp") {
            getIpInfo = 1;
        }
    }

    std::string glRequestVersion = "4.1";
    std::string vulkanRequestVersion = "1.2";

    android::emulation::injectConsoleAgents(
            android::emulation::MockAndroidConsoleFactory());

    std::string glVersion = emugl::OpenglInfo::getInstance()->getGlVersion();
    std::string glVendor = emugl::OpenglInfo::getInstance()->getGlVendor();
    std::string glRenderer = emugl::OpenglInfo::getInstance()->getGlRenderer();
    JsonOperation::getInstance()->setGlInfo(glVendor, glRenderer, glVersion,
                                            glRequestVersion);

    std::string vulApiVersion = emugl::VulkanInfo::getInstance()->getApiVersion();
    std::string vulDriverVersion = emugl::VulkanInfo::getInstance()->getDriverVersion();
    std::string vulVendorId = emugl::VulkanInfo::getInstance()->getVendorId();
    std::string vulDeviceId = emugl::VulkanInfo::getInstance()->getDeviceId();
    std::string vulDeviceType = emugl::VulkanInfo::getInstance()->getDeviceType();
    std::string vulDeviceName = emugl::VulkanInfo::getInstance()->getDeviceName();
    printf("vulApiVersion:%s\n vulDriverVersion:%s\n"
           "vulVendorId:%s\n vulDeviceId:%s\n "
           "vulDeviceType:%s\nvulDeviceName:%s\n",
           vulApiVersion.c_str(), vulDriverVersion.c_str(),
           vulVendorId.c_str(), vulDeviceId.c_str(),
           vulDeviceType.c_str(), vulDeviceName.c_str());

    JsonOperation::getInstance()->setVulkanInfo(vulApiVersion, vulDriverVersion, vulVendorId, vulDeviceId,
                                                vulDeviceType, vulDeviceName, vulkanRequestVersion);

    std::string cpuName = android::getNativeCPUName();
    std::string osVersion = android::getOsVersion();
    JsonOperation::getInstance()->setCpuInfo(cpuName);
    JsonOperation::getInstance()->setOsVersionInfo(osVersion);
    android::DiskInfo diskInfo;
    int diskrv  = android::getDisInfo(&diskInfo);
    printf("---------- get disk return %d\n", diskrv);
    if(diskrv == 0) {
        JsonOperation::getInstance()->setDiskInfo(&diskInfo);
    }

    android::MemoryInfo memInfo;
    int rv = android::getMemoryInfo(&memInfo);
    if(rv == 0) {
        JsonOperation::getInstance()->setMemoryInfo(&memInfo);
    }

    std::string glSubVersion = glVersion.substr(0, 3);
    bool glOk = (glSubVersion >= glRequestVersion);

    std::string vulkanSubVersion = vulApiVersion.substr(0, 3);
    bool vulkanOk = (vulkanSubVersion >= vulkanRequestVersion);

    printf("---------- glOk is %d, vulkanOk is %d\n", glOk, vulkanOk);
    std::string message;
    if(glOk == false) {
        std::string glError = std::string("request glVersion is ") +
                              glRequestVersion + " current glVersion is " +
                              glVersion + ";";
        message += glError;
    }

    if(vulkanOk == false) {
        std::string vulkanError = std::string("request vulkanVersion is ") +
                                  vulkanRequestVersion +
                                  " current vulkanVersion is " + vulApiVersion +
                                  ";";
        message += vulkanError;
    }

    if(message.empty() == false) {
        JsonOperation::getInstance()->setResultMessage(-1, message);
    } else {
        JsonOperation::getInstance()->setResultMessage(0, "success");
    }

    if(getIpInfo == 1) {
        android::IPInfo ipInfo;
        std::string jsonIp = ipInfo.getIp();
        printf("get ip info return:%s\n", jsonIp.c_str());

        if (nlohmann::json::accept(jsonIp)) {
           nlohmann::json ip_json = nlohmann::json::parse(jsonIp);
            std::string ip = ip_json["origin"];
            std::string country = "unkown";
            std::string city = "unkown";
            if(!ip.empty()) {
                // maybe return error: Rate limit hit
                std::string cityJson = ipInfo.getCountryAndCity(ip);
                printf("get cityJson info return:%s\n", cityJson.c_str());
                if(nlohmann::json::accept(cityJson)) {
                    nlohmann::json city_json = nlohmann::json::parse(cityJson);
                    if (city_json.is_object()) {
                        auto countryIt = city_json.find("country");
                        if (countryIt != city_json.end() &&
                            countryIt->is_string()) {
                            country = countryIt->get<std::string>();
                        } else {
                            printf("invalid country info json object, not parse\n");
                        }

                        auto regionIt = city_json.find("region");
                        if (regionIt != city_json.end() &&
                            regionIt->is_string()) {
                            city = regionIt->get<std::string>();
                        } else {
                            printf("invalid region info json object, not parse\n");
                        }
                    } else {
                        printf("invalid city info json object, not parse\n");
                    }
                } else {
                    printf("invalid json format for country info, not parse\n");
                }
            }
            JsonOperation::getInstance()->setIpInfo(ip, country, city);
        } else {
            printf("invalid json format for ip info, not parse\n");
        }

    }

    JsonOperation::getInstance()->saveToFile();

    if(glOk && vulkanOk) {
        return 0;
    }
    return -1;
}
