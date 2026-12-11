/*
 * It's designed to display a prompt window in a console application, creating a
 * separate process with a Qt window internally

 * Copyright 2024 ByteDance Ltd. All rights reserved
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "ShowMessageBox.h"

#include <atomic>
#include <cstring>
#include <mutex>
#include <regex>
#include <vector>

#include "aemu/base/Optional.h"
#include "aemu/base/files/PathUtils.h"
#include "android/base/system/System.h"
#include "android/qt/qt_path.h"
#include "android/utils/debug.h"

static std::once_flag flag;
static std::atomic_bool sInteractiveErrorDialogEnabled{true};

static bool isInteractiveErrorDialogEnabled() {
    return sInteractiveErrorDialogEnabled.load(std::memory_order_relaxed);
}

static std::vector<std::string> getParams(const std::string& text,
                                          const std::string& title,
                                          EmuMessageBox::Icon icon,
                                          const std::vector<std::string>& textArgs = {}) {
#ifdef _WIN32
    std::string appBaseName = "emulator-pemessagebox.exe";
#else
    std::string appBaseName = "emulator-pemessagebox";
#endif

    using android::base::PathUtils;
    using android::base::System;

    std::call_once(flag, []() { initAndroidQtFramework(); });

    auto executableDir = System::get()->getLauncherDirectory();
    std::string appFullPath = PathUtils::join(executableDir, appBaseName);

    if (!System::get()->pathIsFile(appFullPath)) {
        derror("Emulator-pemessagebox path is invalid\n");
        return {};
    }

    int iconIndex = static_cast<int>(icon);
    std::vector<std::string> params = {
        std::move(appFullPath),
        std::move(text),
        std::move(title),
        std::to_string(iconIndex)
    };
    params.insert(params.end(), textArgs.begin(), textArgs.end());
    return params;
}

EmuMessageBox::Button EmuMessageBox::show(std::string text,
                                          std::string title,
                                          Icon icon,
                                          std::vector<std::string> textArgs) {
    using android::base::System;
    if (!isInteractiveErrorDialogEnabled()) {
        return Button::Cancel;
    }

    auto commandLineArgs = getParams(text, title, icon, textArgs);
    if (commandLineArgs.empty()) {
        return Button::Cancel;
    }

    System::ProcessExitCode exitCode;
    auto result = System::get()->runCommandWithResult(
            commandLineArgs, System::kInfinite, &exitCode);
    if (!result.hasValue()) {
        derror("Emulator-pemessagebox start failed, exit code(%d)\n", exitCode);
        return Button::Cancel;
    }

    std::smatch matches;
    std::regex pattern(R"(Current button ID:(\d+))");
    if (!std::regex_search(result.value(), matches, pattern)) {
        return Button::Cancel;
    }

    int buttonID = std::stoi(matches[1].str());
    dinfo("Emulator-pemessagebox button id: (%d)\n", buttonID);

    return static_cast<EmuMessageBox::Button>(buttonID);
}

void EmuMessageBox::configureInteractiveErrorDialog(int argc,
                                                    char** argv,
                                                    bool noQt) {
    bool enabled = !noQt && argv;
    for (int index = 1; enabled && index < argc; ++index) {
        if (!argv[index]) {
            continue;
        }

        if (!strcmp(argv[index], "-no-qt") ||
            !strcmp(argv[index], "-no-window") ||
            !strcmp(argv[index], "-qt-hide-window")) {
            enabled = false;
        }
    }
    sInteractiveErrorDialogEnabled.store(enabled, std::memory_order_relaxed);
}

void EmuMessageBox::showNoWait(std::string text, std::string title, Icon icon) {
    using android::base::System;
    if (!isInteractiveErrorDialogEnabled()) {
        return;
    }

    auto commandLineArgs = getParams(text, title, icon);
    System::get()->runCommand(commandLineArgs);
}
