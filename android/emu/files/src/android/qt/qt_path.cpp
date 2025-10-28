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

#include "android/qt/qt_path.h"

#include <algorithm>  // for max
#include <sstream>    // for stringstream
#include <string>     // for string, basic_string, allo...
#include <vector>     // for vector

#include "aemu/base/Log.h"              // for base
#include "aemu/base/files/PathUtils.h"  // for PathUtils
#include "android/base/system/System.h"    // for System

using namespace android::base;

// Get the base directory for libraries and plugins.
static auto androidQtGetBaseDir(int bitness, const char* emulatorDir)
        -> std::string {
    std::string qtBaseDir =
            android::base::System::get()->envGet("ANDROID_QT_LIB_PATH");
    if (!qtBaseDir.empty()) {
        return qtBaseDir;
    }

    if (bitness == 0) {
        bitness = System::getProgramBitness();
    }

    System* system = System::get();
    const char* const libBitness = bitness == 64 ? "lib64" : "lib";
    std::vector<std::string> subDirVector;
    subDirVector.push_back(emulatorDir != nullptr
                                   ? emulatorDir
                                   : system->getLauncherDirectory());
    subDirVector.emplace_back(libBitness);
    subDirVector.emplace_back("qt");
    std::string qtDir = PathUtils::recompose(subDirVector);

    return qtDir;
}

auto androidQtGetLibraryDir(int bitness, const char* emulatorDir)
        -> std::string {
    std::vector<std::string> subDirVector;
    subDirVector.push_back(androidQtGetBaseDir(bitness, emulatorDir));
    subDirVector.emplace_back("lib");
    std::string qtLibDir = PathUtils::recompose(subDirVector);

    return qtLibDir;
}

auto androidQtGetPluginsDir(int bitness, const char* emulatorDir)
        -> std::string {
    System* system = System::get();
    std::string qtPluginsDir =
            system->envGet("ANDROID_QT_QPA_PLATFORM_PLUGIN_PATH");
    if (!qtPluginsDir.empty()) {
        return qtPluginsDir;
    }

    std::vector<std::string> subDirVector;
    subDirVector.push_back(androidQtGetBaseDir(bitness, emulatorDir));
    subDirVector.emplace_back("plugins");
    qtPluginsDir = PathUtils::recompose(subDirVector);

    return qtPluginsDir;
}

void initAndroidQtFramework(int bitness, const char* emulatorDir) {
#ifdef _WIN32
    const std::string kPathSeparator = ";";
#else
    const std::string kPathSeparator = ":";
#endif
    const std::string kEnvPathName = "PATH";
    const std::string kQtPluginPathName = "QT_QPA_PLATFORM_PLUGIN_PATH";

    std::string qtPluginsPath = androidQtGetPluginsDir(bitness, emulatorDir);
    System::get()->envSet(kQtPluginPathName, qtPluginsPath.c_str());

    std::string qtLibsDir = androidQtGetLibraryDir(bitness, emulatorDir);
    auto parts = PathUtils::decompose(qtLibsDir);
    parts.emplace_back("..");
    parts.emplace_back("..");
    PathUtils::simplifyComponents(&parts);
    std::string lib64Path = PathUtils::recompose(parts);

    std::vector<std::string> subDirVec;
    subDirVec.emplace_back(lib64Path);
    subDirVec.emplace_back("gles_angle");
    std::string glesPath = PathUtils::recompose(subDirVec);

    std::string envPath = System::get()->envGet(kEnvPathName);
    std::ostringstream result;

    result << lib64Path << kPathSeparator << qtLibsDir << kPathSeparator
           << glesPath << kPathSeparator << envPath;

    System::get()->envSet(kEnvPathName, result.str().c_str());
}
