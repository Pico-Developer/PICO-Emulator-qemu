// Copyright 2024 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
#include "android/base/logging/ColorLogSink.h"
#include "absl/strings/str_format.h"
#include "aemu/base/logging/Log.h"

#include <chrono>
#include <cstdint>
#include <ctime>
#include <iostream>

namespace android {
namespace base {

// The current log output handle.
LogOutputHandle* gLogOutputHandle = nullptr;

/** Standard ansi Color codes. */
inline static constexpr std::string_view kColorNoFormat = "";
inline static constexpr std::string_view kColorNormal = "\033[0;39m";
inline static constexpr std::string_view kColorNormalRed = "\033[31m";
inline static constexpr std::string_view kColorNormalGreen = "\033[32m";
inline static constexpr std::string_view kColorNormalBlue = "\033[34m";
inline static constexpr std::string_view kColorNormalMagenta = "\033[35m";
inline static constexpr std::string_view kColorNormalYellow = "\033[33m";
inline static constexpr std::string_view kColorNormalCyan = "\033[36m";
inline static constexpr std::string_view kColorBoldNormal = "\033[0;39m\033[1m";
inline static constexpr std::string_view kColorBoldRed = "\033[1;31m";
inline static constexpr std::string_view kColorBoldGreen = "\033[1;32m";
inline static constexpr std::string_view kColorBoldBlue = "\033[1;34m";
inline static constexpr std::string_view kColorBoldMagenta = "\033[1;35m";
inline static constexpr std::string_view kColorBoldYellow = "\033[1;33m";
inline static constexpr std::string_view kColorBoldCyan = "\033[1;36m";
inline static constexpr std::string_view kColorBgRed = "\033[41m";
inline static constexpr std::string_view kColorBgGreen = "\033[42m";
inline static constexpr std::string_view kColorBgBlue = "\033[44m";
inline static constexpr std::string_view kColorBgMagenta = "\033[45m";
inline static constexpr std::string_view kColorBgYellow = "\033[43m";
inline static constexpr std::string_view kColorBgCyan = "\033[46m";

std::string_view ColorLogSink::TranslateSeverity(
        const absl::LogEntry& entry) const {
    if (entry.verbosity() > 0) {
        switch (entry.verbosity()) {
            case 1:
                return "DEBUG  ";
            case 2:
                return "VERBOSE";
            default:
                return "TRACE  ";
        }
    }
    switch (entry.log_severity()) {
        case absl::LogSeverity::kInfo:
            return "INFO        ";
        case absl::LogSeverity::kWarning:
            return "WARNING     ";
        case absl::LogSeverity::kError:
            return "ERROR       ";
        case absl::LogSeverity::kFatal:
            return "FATAL       ";
    }
}

void ColorLogSink::Send(const absl::LogEntry& entry) {
    // In the FATAL case we get 2 calls.
    // The first will contain the log message.
    // The 2nd call will contain the stacktrace, if any.
    // We will only output the stacktrace if we are logging with high verbosity
    const bool isFatalWithStacktrace =
            entry.log_severity() == absl::LogSeverity::kFatal &&
            !entry.stacktrace().empty();

    if (isFatalWithStacktrace && !mVerbose) {
        return;
    }

    // Prepare log content
    const std::string_view msg = isFatalWithStacktrace
                                         ? entry.stacktrace()
                                         : entry.text_message_with_newline();

    // Format timestamp using standard library to avoid absl::LocalTimeZone()
    // issues on Windows where it may return UTC instead of local timezone.
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            now.time_since_epoch())
                            .count() %
                    1000;
    const auto time_t_now = std::chrono::system_clock::to_time_t(now);

    std::tm tm_now{};
#if defined(_WIN32)
    localtime_s(&tm_now, &time_t_now);
#else
    localtime_r(&time_t_now, &tm_now);
#endif

    const std::string time =
            absl::StrFormat("%02d:%02d:%02d.%03lld", tm_now.tm_hour,
                            tm_now.tm_min, tm_now.tm_sec,
                            static_cast<long long>(ms));
    const std::string_view severity = TranslateSeverity(entry);
    const auto color = Color(entry.log_severity());

    const std::string logContent = [&]() {
        if (mVerbose) {
            return absl::StrFormat("%s %d %s %s:%d | %s", time, entry.tid(),
                                   severity, entry.source_basename(),
                                   entry.source_line(), msg);
        }
        return absl::StrFormat("%s %s | %s", time, severity, msg);
    }();

    // Output
    *mOutputStream << color << logContent;
    if (gLogOutputHandle) {
        gLogOutputHandle->doHandle(logContent);
    }

    if (mUseColor) {
        *mOutputStream << kColorNormal;
    }
}

std::string_view ColorLogSink::Color(absl::LogSeverity severity) const {
    if (!mUseColor) {
        return kColorNoFormat;
    }
    switch (severity) {
        case absl::LogSeverity::kInfo:
            return kColorNormal;
        case absl::LogSeverity::kWarning:
            return kColorNormalYellow;
        case absl::LogSeverity::kError:
            return kColorNormalRed;
        case absl::LogSeverity::kFatal:
            return kColorBoldRed;
        default:
            return kColorNoFormat;
    }
}

//static
LogOutputHandle* LogOutputHandle::setNewHandle(LogOutputHandle* newHandle) {
    LogOutputHandle* ret = gLogOutputHandle;
    gLogOutputHandle = newHandle;
    return ret;
}

};  // namespace base
}  // namespace android
