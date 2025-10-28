// Copyright 2015 The Android Open Source Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "android/emulation/ConfigDirs.h"

#include <unistd.h>   // for getuid
#include <algorithm>  // for max
#include <cassert>    // for assert
#include <cerrno>     // for errno
#include <cstdio>     // for printf
#include <cstring>    // for strerror
#include <ostream>    // for operator<<, basic_ost...
#include <fstream>
#include <string_view>
#include <vector>      // for vector

#include <nlohmann/json.hpp>
#include "aemu/base/files/PathUtils.h"       // for PathUtils, pj
#include "aemu/base/logging/CLog.h"          // for LOG, LogMessage
#include "aemu/base/memory/LazyInstance.h"   // for LazyInstance, LAZY_IN...
#include "aemu/base/synchronization/Lock.h"  // for Lock, AutoLock
#include "android/base/system/System.h"      // for System
#include "android/utils/dirscanner.h"
#include "android/utils/file_io.h"           // for android_stat
#include "android/utils/ini.h"
#include "android/utils/path.h"              // for path_mkdir_if_needed

namespace android {

using ::android::base::AutoLock;
using ::android::base::LazyInstance;
using ::android::base::Lock;
using ::android::base::PathUtils;
using ::android::base::pj;
using ::android::base::System;

// Name of the Android configuration directory under $HOME.
//modify .andorid to picoAvdConfig,because .android make mac sign fail
//static const char kAndroidSubDir[] = ".android";
static const char kAndroidSubDir[] = "picoAvdConfig";
// Subdirectory for AVD data files.
static const char kAvdSubDir[] = "avd";

// Current discovery path
class DiscoveryPathState {
public:
    Lock lock;
    std::string path;
};

static LazyInstance<DiscoveryPathState> sDiscoveryPathState =
        LAZY_INSTANCE_INIT;

static std::string getPicoDataDirForMacOSApp() {
    //for macOS emulator.app
    std::string launchDir = System::get()->getLauncherDirectory();
    dinfo("get Pico Data Dir For MacOSApp launchDir %s", launchDir.c_str());

    std::string srcModifyTime;
    std::string srcIniFile, srcDataDir;
    std::string srcPicoConfig, srcAvd;

    std::string dstPicoData, dstPicoConfig, dstAvd;

    std::vector<std::string> macParts = PathUtils::decompose(launchDir);
    if(std::find(macParts.begin(), macParts.end(), "Contents")!= macParts.end()
        && std::find(macParts.begin(), macParts.end(), "MacOS")!= macParts.end()){
        macParts.pop_back();
        macParts.emplace_back("Resources");
        PathUtils::simplifyComponents(&macParts);
        std::string srcData = PathUtils::recompose(macParts);
        srcPicoConfig = PathUtils::join(srcData, kAndroidSubDir);
        if (System::get()->pathIsDir(srcPicoConfig)) {
            srcAvd = PathUtils::join(srcPicoConfig.c_str(), kAvdSubDir);
        }
    } else {
        dwarning("get Pico Data Dir %s is not macOS app dir, return empty", launchDir.c_str());
        return "";
    }

    if (System::get()->pathExists(srcAvd.c_str())) {
        DirScanner* scanner = dirScanner_new(srcAvd.c_str());
        if (scanner) {
            for (;;) {
                const char* subdir = dirScanner_next(scanner);
                if (subdir) {
                    const char *dot = strrchr(subdir, '.');
                    if (dot && strcmp(dot, ".ini") == 0) {
                        srcIniFile = subdir;
                    } else {
                        srcDataDir = subdir;
                    }
                } else {
                    break;
                }
            }
            dirScanner_free(scanner);
        }
    } else {
        dwarning("get Pico Data Dir  %s not exist \n", srcAvd.c_str());
        return "";
    }

    struct stat st;
    if (!android_stat(launchDir.c_str(), &st)) {
        srcModifyTime = std::to_string(st.st_ctime);
    } else {
        dwarning("get Pico Data get mtime fail for %s", launchDir.c_str());
        return "";
    }

    dinfo("get Pico Data Dir launchDir: %s, ctime is:%s\n", launchDir.c_str(), srcModifyTime.c_str());

    auto home = System::get()->getHomeDirectory();
    dstPicoData = PathUtils::join(home.c_str(), ".picoEmulator");
    if (!System::get()->pathExists(dstPicoData.c_str())) {
        if (path_mkdir_if_needed(dstPicoData.c_str(), 0700) == -1) {
            dwarning("Unable to create %s due to %d: %s", dstPicoData.c_str(),
                  errno, strerror(errno));
        }
    }

    // ~/.picoEmulator/1742891197/
    // ~/.picoEmulator/1742891197/avd/Pico_34.ini
    // ~/.picoEmulator/1742891197/avd/Pico_34_avd
    dstPicoConfig = PathUtils::join(dstPicoData.c_str(), srcModifyTime.c_str());
    if (!System::get()->pathExists(dstPicoConfig.c_str())) {
        if (path_mkdir_if_needed(dstPicoConfig.c_str(), 0700) == -1) {
            dwarning("Unable to create %s due to %d: %s", dstPicoConfig.c_str(),
                  errno, strerror(errno));
        }
    }

    dstAvd = PathUtils::join(dstPicoConfig.c_str(), kAvdSubDir);

    std::string setting = PathUtils::join(dstPicoData.c_str(), "settings.json");
    if (!System::get()->pathExists(setting.c_str())) {
        // json file not exist, create it
        std::ofstream outfile(setting);
        if (outfile.is_open()) {
            dinfo("get Pico Data Dir create %s success", setting.c_str());
            outfile.close();
        } else {
            dwarning("get Pico Data Dir create %s fail", setting.c_str());
        }
    }

    std::ifstream file(setting);
    if (!file.is_open()) {
        dwarning("get Pico Data Dir open %s fail", setting.c_str());
        return "";
    }

    std::string jsoncontent((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
    file.close();

    nlohmann::json j;
    if (nlohmann::json::accept(jsoncontent)) {
        j = nlohmann::json::parse(jsoncontent);
        bool find = false;
        bool jsonUpdate = false;
        auto& data = j["data"];
        for (auto it = data.begin(); it != data.end();) {
            std::string sourcePath = (*it)["sourcePath"];
            std::string time = (*it)["ctime"];
            std::string dataDir = (*it)["dataDir"];
            if (sourcePath == launchDir && srcModifyTime == time) {
                dinfo("get Pico Data Dir find launchDir in json, and time equal\n");
                find = true;
                ++it;
            } else {
                //1. This was created by the current path emulator, but the ctime inconsistency，
                //   indicates it was actually created by a previous emulator.
                //   Since that emulator has been deleted,
                //   the corresponding data directory should also be removed.

                //2. This directory was created by a previous emulator instance.
                //   Since the emulator has been uninstalled,
                //   the corresponding data directory should be removed.
                if(sourcePath == launchDir || !System::get()->pathExists(sourcePath.c_str())) {
                    std::string olddataDir = PathUtils::join(dstPicoData.c_str(), dataDir);
                    dinfo("get Pico Data Dir  delete olddataDir:%s\n", olddataDir.c_str());
                    if (System::get()->pathExists(olddataDir.c_str())) {
                        path_delete_dir(olddataDir.c_str());
                    }
                    it = data.erase(it);
                    jsonUpdate = true;
                } else {
                    ++it;
                }
            }
        }

        if (!find) {
            dinfo("get Pico Data Dir not find launchDir in json, update\n");
            nlohmann::json itemObj = nlohmann::json::object();
            itemObj["sourcePath"] = launchDir;
            itemObj["ctime"] = srcModifyTime;
            itemObj["dataDir"] = srcModifyTime;
            data.push_back(itemObj);
            jsonUpdate = true;
        }
        if (jsonUpdate) {
            std::ofstream outfile(setting);
            if (outfile.is_open()) {
                outfile << j.dump(4);
                outfile.close();
                dinfo("get Pico Data Dir %s already update", setting.c_str());
            } else {
                dwarning("get Pico Data Dir can't open %s", setting.c_str());
            }
        }
    } else {
        dinfo("get Pico Data Dir %s is empty, create new item\n", setting.c_str());
        j["data"] = nlohmann::json::array();
        nlohmann::json itemObj = nlohmann::json::object();
        itemObj["sourcePath"] = launchDir;
        itemObj["ctime"] = srcModifyTime;
        itemObj["dataDir"] = srcModifyTime;
        j["data"].push_back(itemObj);

        std::ofstream outfile(setting);
        if (outfile.is_open()) {
            outfile << j.dump(4);
            outfile.close();
            dinfo("get Pico Data Dir write new item to %s", setting.c_str());
        } else {
            dwarning("get Pico Data Dir open %s for write new item fail", setting.c_str());
        }
    }

    std::string newPicoDataDir = PathUtils::join(dstAvd.c_str(), srcDataDir);
    std::string newPicoIniFile = PathUtils::join(dstAvd.c_str(), srcIniFile);

    if (!System::get()->pathExists(newPicoDataDir.c_str()) ||
        !System::get()->pathExists(newPicoIniFile.c_str())) {
        dinfo("get Pico Data Dir delete dir %s\n", dstAvd.c_str());
        path_delete_dir(dstAvd.c_str());
        dinfo("get Pico Data Dir copy dir from %s to %s\n", srcPicoConfig.c_str(), dstPicoConfig.c_str());
        path_copy_dir(dstPicoConfig.c_str(), srcPicoConfig.c_str());
    }
    return dstPicoConfig;
}

// static
auto ConfigDirs::getUserDirectory() -> std::string {
    static std::string userDir;
    if(!userDir.empty()){
        dprint("getUser Directory userDir not empty, ====== return %s\n", userDir.c_str());
        return userDir;
    }

    do {
        System* system = System::get();
        std::string home = system->envGet("ANDROID_SDK_HOME");
        if (!home.empty()) {
            auto homeOldWay = PathUtils::join(home, kAndroidSubDir);
            userDir = system->pathIsDir(homeOldWay) ? homeOldWay : home;
            dinfo("getUser Directory userDir use env ANDROID_SDK_HOME: %s\n", userDir.c_str());
            break;
        }

        std::string launchDir = system->getLauncherDirectory();
        auto parts = PathUtils::decompose(launchDir);
        for (int i = 0; i < 3 && parts.size() > 1; ++i) {
            parts.emplace_back("..");
            PathUtils::simplifyComponents(&parts);
            home = PathUtils::recompose(parts);
            std::string platformsPath = PathUtils::join(home, kAndroidSubDir);
            if (system->pathIsDir(platformsPath)) {
                userDir = platformsPath;
                dinfo("getUser Directory userDir use current relative directory ====== return %s\n",
                        userDir.c_str());
                break;
            }
        }

        if (!userDir.empty()) {
            break;
        }
#if defined (__APPLE__)
    userDir = getPicoDataDirForMacOSApp();
    dinfo("getUser Directory userDir use get pico data dir ====== return %s\n", userDir.c_str());
#else
        home = system->getHomeDirectory();
        if (home.empty()) {
            home = system->getTempDir();
            if (home.empty()) {
                home = "/tmp";
            }
        }
        userDir = PathUtils::join(home, kAndroidSubDir);
        dinfo("getUser Directory userDir use Home or temp ====== return %s\n", userDir.c_str());
#endif
    }while(0);

    dinfo("getUser Directory finaly userDir  ====== return %s\n", userDir.c_str());
    return userDir;
}

// static
auto ConfigDirs::getAvdRootDirectory() -> std::string {
    static std::string avdRoot;
    if(!avdRoot.empty()) {
        dprint("get avd root dir avdRoot not empty return:%s", avdRoot.c_str());
        return avdRoot;
    }

    do {
        System* system = System::get();
        // The search order here should match that in AndroidLocation.java
        // in Android Studio. Otherwise, Studio and the Emulator may find
        // different AVDs. Or one may find an AVD when the other doesn't.
        std::string dir = system->envGet("ANDROID_AVD_HOME");
        if (!dir.empty() && system->pathIsDir(dir)) {
            avdRoot = dir;
            dinfo("get avd root dir use env ANDROID_AVD_HOME:%s", avdRoot.c_str());
            break;
        }

        dir = getAvdRootDirectoryWithPrefsRoot(
            system->envGet("ANDROID_SDK_HOME"));
        if (!dir.empty()) {
            avdRoot = dir;
            dinfo("get avd root dir use env ANDROID_SDK_HOME:%s", avdRoot.c_str());
            break;
        }  // ANDROID_PREFS_ROOT/ANDROID_SDK_HOME is defined but bad. In this case,

        avdRoot = PathUtils::join(getUserDirectory(), kAvdSubDir);
        dinfo("get avd root dir use user directory:%s", avdRoot.c_str());
    } while(0);

    dinfo("get avd root dir finaly return :%s", avdRoot.c_str());
    return avdRoot;
}

// static
auto ConfigDirs::getSdkRootDirectoryByEnv(bool verbose) -> std::string {
    static std::string sdkRoot;
    if (!sdkRoot.empty()) {
        dprint("getSdkRootDirectoryByEnv sdkRoot not empty return:%s", sdkRoot.c_str());
        return sdkRoot;
    }

    auto* system = System::get();
    if (verbose) {
        dinfo("checking ANDROID_HOME for valid sdk root.");
    }
    std::string dir = system->envGet("ANDROID_HOME");
    if ((static_cast<unsigned int>(!dir.empty()) != 0U) &&
        isValidSdkRoot(dir, verbose)) {
        dinfo("getSdkRootDirectoryByEnv use env ANDROID_HOME:%s", dir.c_str());
        sdkRoot = dir;
        return sdkRoot;
    }

    if (verbose) {
        dinfo("checking ANDROID_SDK_ROOT for valid sdk root.");
    }
    // ANDROID_HOME is not good. Try ANDROID_SDK_ROOT.
    dir = system->envGet("ANDROID_SDK_ROOT");
    if (static_cast<unsigned int>(!dir.empty()) != 0U) {
        // Unquote a possibly "quoted" path.
        if (dir[0] == '"') {
            assert(dir.back() == '"');
            dir.erase(0, 1);
            dir.pop_back();
        }
        if (isValidSdkRoot(dir, verbose)) {
            sdkRoot = dir;
            dinfo("getSdkRootDirectoryByEnv use env ANDROID_SDK_ROOT:%s", dir.c_str());
            return sdkRoot;
        }
    } else if (verbose) {
        dwarning("ANDROID_SDK_ROOT is missing.");
    }
    dinfo("getSdkRootDirectoryByEnv return empty");
    return {};
}

auto ConfigDirs::getSdkRootDirectoryByPath(bool verbose) -> std::string {
    auto* system = System::get();
    auto launcherDir = system->getLauncherDirectory();

    auto parts = PathUtils::decompose(launcherDir);
    std::string sdkRoot = PathUtils::recompose(parts);
    for (int i = 0; i < 3 && parts.size() > 1; ++i) {
        parts.emplace_back("..");
        PathUtils::simplifyComponents(&parts);
        sdkRoot = PathUtils::recompose(parts);
        if (verbose) {
            dinfo("guessed sdk root is %s", sdkRoot.c_str());
        }
        if (isValidSdkRoot(sdkRoot, verbose)) {
            dinfo("get sdk root directory byPath use current "
                  "relative directory return %s\n", sdkRoot.c_str());
            return sdkRoot;
        }
        if (verbose) {
            dinfo("guessed sdk root %s does not seem to be valid",
                  sdkRoot.c_str());
        }
    }

#if defined (__APPLE__)
        auto macParts = PathUtils::decompose(launcherDir);
        if(std::find(macParts.begin(), macParts.end(), "Contents")!= macParts.end()
            && std::find(macParts.begin(), macParts.end(), "MacOS")!= macParts.end()){
            macParts.pop_back();
            macParts.emplace_back("Resources");
            PathUtils::simplifyComponents(&macParts);
            std::string macSdkRoot = PathUtils::recompose(macParts);
            if (isValidSdkRoot(macSdkRoot, verbose)) {
                dinfo("get sdk root directory byPath use Contents/Resoucrs return %s\n", 
                       macSdkRoot.c_str());
                return macSdkRoot;
            }
        }
#endif

    if (verbose) {
        dwarning("invalid sdk root %s", sdkRoot.c_str());
    }
    return {};
}

// static
auto ConfigDirs::getSdkRootDirectory(bool verbose) -> std::string {
    static std::string sdkRoot;
    if (!sdkRoot.empty()) {
        dprint("getSdkRootDirectory sdkRoot not empty return:%s", sdkRoot.c_str());
        return sdkRoot;
    }

    std::string dir = getSdkRootDirectoryByEnv(verbose);
    if (!dir.empty()) {
        sdkRoot = dir;
        dinfo("getSdkRootDirectory use getSdkRootDirectoryByEnv finaly === return:%s", sdkRoot.c_str());
        return sdkRoot;
    }

    if (verbose) {
        printf("emulator: WARN: Cannot find valid sdk root from environment "
               "variable ANDROID_HOME nor ANDROID_SDK_ROOT,"
               "Try to infer from emulator's path\n");
    }

    // Otherwise, infer from the path of the emulator's binary.
    dir = getSdkRootDirectoryByPath(verbose);
    sdkRoot = dir;
    dinfo("getSdkRootDirectory use getSdkRootDirectoryByPath finaly === return:%s", sdkRoot.c_str());
    return sdkRoot;
}

// static
auto ConfigDirs::isValidSdkRoot(const std::string& rootPath, bool verbose)
        -> bool {
    if (rootPath.empty()) {
        if (verbose) {
            printf("emulator: WARN: empty sdk root\n");
        }
        return false;
    }
    System* system = System::get();
    if (!system->pathIsDir(rootPath) || !system->pathCanRead(rootPath)) {
        if (verbose) {
            if (!system->pathIsDir(rootPath)) {
                printf("emulator: WARN: %s is not a directory, and canot be "
                       "sdk root\n",
                       rootPath.c_str());
            } else if (!system->pathCanRead(rootPath)) {
                printf("emulator: WARN: %s is not readable, and canot be sdk "
                       "root\n",
                       rootPath.c_str());
            }
        }
        return false;
    }

    std::string systemImagesPath = PathUtils::join(rootPath, "system-images");
    if (!system->pathIsDir(systemImagesPath)) {
        if (verbose) {
            dwarning(
                    "system-images subdirectory is missing "
                    "under %s, please install it",
                    rootPath.c_str());
        }
        return false;
    }

    return true;
}

// static
auto ConfigDirs::isValidAvdRoot(const std::string_view& avdPath) -> bool {
    if (avdPath.empty()) {
        return false;
    }
    System* system = System::get();
    if (!system->pathIsDir(avdPath) || !system->pathCanRead(avdPath)) {
        return false;
    }
    std::string avdAvdPath = PathUtils::join(avdPath.data(), kAvdSubDir);
    return system->pathIsDir(avdAvdPath);
}

auto ConfigDirs::getAvdRootDirectoryWithPrefsRoot(const std::string& path)
        -> std::string {
    if (path.empty()) {
        return {};
    }

    // ANDROID_PREFS_ROOT is defined
    if (isValidAvdRoot(path)) {
        // ANDROID_PREFS_ROOT is good
        return PathUtils::join(path, kAvdSubDir);
    }

    std::string avdRoot = PathUtils::join(path, kAndroidSubDir);
    if (isValidAvdRoot(avdRoot)) {
        // ANDROID_PREFS_ROOT/.android is good
        return PathUtils::join(avdRoot, kAvdSubDir);
    }

    return {};
}

using discovery_dir = struct discovery_dir {
    const char* root_env;
    const char* subdir;
};

#if defined(_WIN32)
discovery_dir discovery{"LOCALAPPDATA", "Temp"};
#elif defined(__linux__)
discovery_dir discovery{"XDG_RUNTIME_DIR", ""};
#elif defined(__APPLE__)
discovery_dir discovery{"HOME", "Library/Caches/TemporaryItems"};
#else
#error This platform is not supported.
#endif

static auto getAlternativeRoot() -> std::string {
#ifdef __linux__
    auto uid = getuid();
    auto discovery = pj("/run/user/", std::to_string(uid));
    if (System::get()->pathExists(discovery)) {
        return discovery;
    }
#endif

    // Reverting to the standard emulator user directories
    return ConfigDirs::getUserDirectory();
}

auto ConfigDirs::getDiscoveryDirectory() -> std::string {
    auto root = System::get()->getEnvironmentVariable(discovery.root_env);
    if (root.empty()) {
        // Reverting to the alternative root if these environment variables do
        // not exist.
        dwarning(
                "Using fallback path for the emulator registration "
                "directory.");
        root = getAlternativeRoot();
    } else {
        root = pj(root, discovery.subdir);
    }

    //auto desired_directory = pj({root, "avd", "running"});
    auto desired_directory = pj({root, "avd", "pico_running"});
    auto path = PathUtils::decompose(desired_directory);
    PathUtils::simplifyComponents(&path);
    auto recomposed = PathUtils::recompose(path);
    if (!System::get()->pathExists(recomposed)) {
        if (path_mkdir_if_needed(recomposed.c_str(), 0700) == -1) {
            dinfo("Unable to create %s due to %d: %s", recomposed,
                  errno, strerror(errno));
        }
    }
    return recomposed;
}



}  // namespace android
