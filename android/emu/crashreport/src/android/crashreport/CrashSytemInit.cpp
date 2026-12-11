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
#include <array>
#include <cerrno>
#include <ctime>
#include <fstream>
#include <map>     // for map
#include <memory>  // for unique_ptr
#include <string>  // for basic_string, operator<
#include <thread>
#include <vector>  // for vector<>::iterator

#include "aemu/base/files/PathUtils.h"      // for pj, PathUtils
#include "aemu/base/logging/CLog.h"         // for dinfo, dwarning
#include "aemu/base/memory/LazyInstance.h"  // for LazyInstance, LAZY_IN...
#include "aemu/base/system/Win32UnicodeString.h"
#include "aemu/base/trackingEvent.h"
#include "android/base/system/System.h"  // for System
#include "android/console.h"  // for getConsoleAgents()->emu->isOversea
#include "android/crashreport/CrashArtifactPipe.h"
#include "android/crashreport/CrashConsent.h"   // for CrashReportDatabase
#include "android/crashreport/CrashReporter.h"  // for CrashReporter
#include "android/crashreport/Uploader.h"
#include "android/version.h"                     // for EMULATOR_FULL_VERSION...
#include "client/crash_report_database.h"        // for CrashReportDatabase::...
#include "client/crashpad_client.h"              // for CrashpadClient
#include "client/settings.h"                     // for Settings
#include "mini_chromium/base/files/file_path.h"  // for FilePath
#include "util/misc/uuid.h"                      // for UUID

#ifdef _WIN32
#include <io.h>
#include <signal.h>
#include <tchar.h>
#include <windows.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#else
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

#include "util/posix/signals.h"
#endif

using android::base::LazyInstance;
using android::base::PathUtils;
using android::base::System;
using crashpad::CrashReportDatabase;

namespace {

constexpr int kCrashEventType = 5;
volatile sig_atomic_t g_crashEventReported = 0;

void reportCrashEventToTracker() {
    if (g_crashEventReported) {
        dinfo("Crash event report skipped: already reported.");
        return;
    }
    g_crashEventReported = 1;
    dinfo("Crash detected: reporting event type %d to PicoEventTracker.",
          kCrashEventType);
    android::base::tracking_event_send(kCrashEventType, "{}");
}

static ::base::FilePath toNativeFilePath(const std::string& path) {
    return ::base::FilePath(PathUtils::asUnicodePath(path.c_str()).c_str());
}

#ifdef __APPLE__
static std::string g_coreaudio_attachment_path;

static std::string coreAudioAttachmentPath(const std::string& pico_log_path) {
    const size_t last_slash = pico_log_path.find_last_of('/');
    if (last_slash == std::string::npos) {
        return "coreaudio.log";
    }
    return pico_log_path.substr(0, last_slash + 1) + "coreaudio.log";
}

static void prepareCoreAudioAttachment() {
    if (g_coreaudio_attachment_path.empty()) {
        return;
    }

    const std::string coreaudio_log =
            System::get()->envGet("PICO_EMU_COREAUDIO_LOG_PATH");
    if (coreaudio_log.empty() || coreaudio_log == g_coreaudio_attachment_path) {
        return;
    }

    std::ifstream input(coreaudio_log, std::ios::binary);
    std::ofstream output(g_coreaudio_attachment_path,
                         std::ios::binary | std::ios::trunc);
    if (!input.is_open() || !output.is_open()) {
        return;
    }

    output << input.rdbuf();
}
#endif

static std::string filePathToLogString(const ::base::FilePath& path) {
#ifdef _WIN32
    android::base::Win32UnicodeString wide_path(path.value().c_str());
    return wide_path.toString();
#else
    return path.value();
#endif
}

// =============================================================================
// Platform-Specific Crash Handlers
// =============================================================================

#ifdef _WIN32

LPTOP_LEVEL_EXCEPTION_FILTER g_previous_windows_exception_filter = nullptr;
using SignalHandler = void (*)(int);
SignalHandler g_previous_sigabrt_handler = SIG_DFL;

// Windows unhandled exception filter.
LONG WINAPI WindowsExceptionFilter(EXCEPTION_POINTERS* exception_info) {
    const auto exception_code =
            exception_info && exception_info->ExceptionRecord
                    ? exception_info->ExceptionRecord->ExceptionCode
                    : 0UL;
    dinfo("WindowsExceptionFilter invoked. exception_code=0x%08lx "
          "has_previous_filter=%d",
          exception_code, g_previous_windows_exception_filter ? 1 : 0);
    reportCrashEventToTracker();
    android::crashreport::CaptureCrashArtifactsBestEffort();
    if (g_previous_windows_exception_filter) {
        dinfo("WindowsExceptionFilter chaining to previous filter.");
        return g_previous_windows_exception_filter(exception_info);
    }
    dinfo("WindowsExceptionFilter has no previous filter, continuing search.");
    return EXCEPTION_CONTINUE_SEARCH;
}

void WindowsAbortSignalHandler(int signum) {
    reportCrashEventToTracker();
    android::crashreport::CaptureCrashArtifactsBestEffort();

    if (g_previous_sigabrt_handler && g_previous_sigabrt_handler != SIG_DFL &&
        g_previous_sigabrt_handler != SIG_IGN &&
        g_previous_sigabrt_handler != SIG_ERR) {
        g_previous_sigabrt_handler(signum);
    }
}
#elif defined(__linux__)

// Linux first-chance exception handler.
bool CrashArtifactFirstChanceHandler(int signo,
                                     siginfo_t* /* siginfo */,
                                     ucontext_t* /* context */) {
    if (signo != crashpad::Signals::kSimulatedSigno) {
        reportCrashEventToTracker();
    }
    android::crashreport::CaptureCrashArtifactsBestEffort();
    return false;  // Let Crashpad continue handling
}

#elif defined(__APPLE__)

// macOS waits in the signal path only long enough for the pre-started worker
// to finish a best-effort guest artifact request. Keep this bounded, but large
// enough to cover the current guest collection path.
constexpr int kMacOSCrashArtifactWaitMs = 10000;
int g_macos_request_pipe_fds[2] = {-1, -1};
int g_macos_done_pipe_fds[2] = {-1, -1};
volatile sig_atomic_t g_macos_capture_requested = 0;

bool setFdFlags(int fd, int cmd, int flags) {
    return fd >= 0 && fcntl(fd, cmd, flags) == 0;
}

bool setCloseOnExec(int fd) {
    const int current_flags = fcntl(fd, F_GETFD);
    return current_flags >= 0 &&
           setFdFlags(fd, F_SETFD, current_flags | FD_CLOEXEC);
}

bool setNonBlocking(int fd) {
    const int current_flags = fcntl(fd, F_GETFL);
    return current_flags >= 0 &&
           setFdFlags(fd, F_SETFL, current_flags | O_NONBLOCK);
}

void closePipeIfOpen(int* fd) {
    if (fd && *fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

void closeMacOSCrashArtifactPipes() {
    closePipeIfOpen(&g_macos_request_pipe_fds[0]);
    closePipeIfOpen(&g_macos_request_pipe_fds[1]);
    closePipeIfOpen(&g_macos_done_pipe_fds[0]);
    closePipeIfOpen(&g_macos_done_pipe_fds[1]);
}

timespec monotonicDeadlineAfterMs(int timeout_ms) {
    timespec deadline = {};
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += static_cast<long>(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }
    return deadline;
}

bool deadlineReached(const timespec& deadline) {
    timespec now = {};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return true;
    }
    if (now.tv_sec != deadline.tv_sec) {
        return now.tv_sec > deadline.tv_sec;
    }
    return now.tv_nsec >= deadline.tv_nsec;
}

void waitForMacOSCrashArtifactWorker() {
    if (g_macos_done_pipe_fds[0] < 0) {
        return;
    }

    const timespec deadline =
            monotonicDeadlineAfterMs(kMacOSCrashArtifactWaitMs);
    uint8_t done = 0;
    while (!deadlineReached(deadline)) {
        const ssize_t read_size =
                read(g_macos_done_pipe_fds[0], &done, sizeof(done));
        if (read_size == static_cast<ssize_t>(sizeof(done))) {
            return;
        }
        if (read_size < 0 && errno != EAGAIN && errno != EWOULDBLOCK &&
            errno != EINTR) {
            return;
        }
    }
}

void macOSCrashArtifactWorkerMain() {
    uint8_t request = 0;
    while (true) {
        const ssize_t read_size =
                read(g_macos_request_pipe_fds[0], &request, sizeof(request));
        if (read_size == static_cast<ssize_t>(sizeof(request))) {
            prepareCoreAudioAttachment();
            android::crashreport::CaptureCrashArtifactsBestEffort();
            const uint8_t done = 1;
            (void)write(g_macos_done_pipe_fds[1], &done, sizeof(done));
            continue;
        }
        if (read_size < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
}

bool StartMacOSCrashArtifactWorker() {
    if (pipe(g_macos_request_pipe_fds) != 0 ||
        pipe(g_macos_done_pipe_fds) != 0) {
        closeMacOSCrashArtifactPipes();
        return false;
    }
    if (!setCloseOnExec(g_macos_request_pipe_fds[0]) ||
        !setCloseOnExec(g_macos_request_pipe_fds[1]) ||
        !setCloseOnExec(g_macos_done_pipe_fds[0]) ||
        !setCloseOnExec(g_macos_done_pipe_fds[1]) ||
        !setNonBlocking(g_macos_done_pipe_fds[0])) {
        closeMacOSCrashArtifactPipes();
        return false;
    }

    std::thread(macOSCrashArtifactWorkerMain).detach();
    return true;
}

// macOS signal handler.
void CrashArtifactSignalHandler(int signo,
                                siginfo_t* /* siginfo */,
                                void* /* context */) {
    const int saved_errno = errno;
    reportCrashEventToTracker();
    // Signal context only wakes the pre-started worker thread and waits for a
    // bounded amount of time. The actual capture runs in the worker thread.
    if (!g_macos_capture_requested && g_macos_request_pipe_fds[1] >= 0) {
        g_macos_capture_requested = 1;
        const uint8_t request = 1;
        if (write(g_macos_request_pipe_fds[1], &request, sizeof(request)) ==
            static_cast<ssize_t>(sizeof(request))) {
            waitForMacOSCrashArtifactWorker();
        }
    }
    errno = saved_errno;
    // The handler is registered with SA_RESETHAND, so re-raising invokes the
    // default disposition without extra work in the signal context.
    raise(signo);
}

// Registers signal handlers for macOS crash signals.
void RegisterMacOSSignalHandlers() {
    constexpr std::array<int, 6> kCrashSignals = {
            SIGSEGV,  // Segmentation violation
            SIGBUS,   // Bus error
            SIGABRT,  // Abort
            SIGILL,   // Illegal instruction
            SIGFPE,   // Floating point exception
            SIGSYS,   // Bad system call
    };

    struct sigaction sa = {};
    sa.sa_sigaction = CrashArtifactSignalHandler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);

    for (const int signo : kCrashSignals) {
        if (sigaction(signo, &sa, nullptr) != 0) {
            dwarning("Failed to register signal handler for signal: %d", signo);
        }
    }
}
#endif

}  // namespace

namespace android {
namespace crashreport {

#ifdef NDEBUG
constexpr char kCrashURL[] = "https://clients2.google.com/cr/report";
#else
constexpr char kCrashURL[] = "https://clients2.google.com/cr/staging_report";
#endif
constexpr char kCrashpadHandler[] = "crashpad_handler";

// =============================================================================
// CrashSystem Implementation
// =============================================================================

class CrashSystem {
public:
    CrashSystem()
        : client_(std::make_unique<crashpad::CrashpadClient>()),
          consent_provider_(consentProvider()) {}
    CrashSystem(const CrashSystem&) = delete;
    CrashSystem& operator=(const CrashSystem&) = delete;

    // Returns the process-wide crash system singleton.
    static CrashSystem* get();

    bool active() const { return initialized_; }

    bool initialize();

    void uploadEntries();

    void setConsentProvider(CrashConsent* replacement) {
        consent_provider_.reset(replacement);
    }

private:
    // Uploads or removes a single report after consent has been resolved.
    void processReport(const CrashReportDatabase::Report& report);

    std::unique_ptr<crashpad::CrashpadClient> client_;
    std::unique_ptr<CrashReportDatabase> database_;
    std::unique_ptr<CrashConsent> consent_provider_;
    ::base::FilePath database_path_;
    bool initialized_ = false;
};

bool CrashSystem::initialize() {
    if (initialized_) {
        return true;
    }

    auto* const system = System::get();
    const auto handler_path =
            toNativeFilePath(system->findBundledExecutable(kCrashpadHandler));
    if (handler_path.empty()) {
        dwarning("Crash handler not found, crash reporting disabled.");
        return false;
    }

    const auto database_directory =
            system->envGet("ANDROID_EMU_CRASH_REPORTING_DATABASE");
    database_path_ = database_directory.empty()
                             ? CrashReporter::databaseDirectory()
                             : toNativeFilePath(database_directory);

    const auto metrics_path = ::base::FilePath();
    const auto annotations = std::map<std::string, std::string>{
            {"prod", "AndroidEmulator"}, {"ver", EMULATOR_FULL_VERSION_STRING}};

    // Collect the static attachments known at process startup.
    std::vector<::base::FilePath> attachments;
    attachments.reserve(4);
    const std::string pico_log = system->envGet("PICO_EMU_LOG_PATH");
    if (!pico_log.empty()) {
        attachments.push_back(toNativeFilePath(pico_log));
    }

#ifdef __APPLE__
    if (!pico_log.empty()) {
        g_coreaudio_attachment_path = coreAudioAttachmentPath(pico_log);
        unlink(g_coreaudio_attachment_path.c_str());
        attachments.push_back(toNativeFilePath(g_coreaudio_attachment_path));
    }
#endif

    PrepareCrashArtifactAttachments(&attachments);

    database_ = CrashReportDatabase::Initialize(database_path_);
    if (database_ && database_->GetSettings()) {
        database_->GetSettings()->SetUploadsEnabled(false);
    }

    std::string oversea_arg =
            std::string("--is_oversea=") +
            (getConsoleAgents()->emu->isOversea() ? "1" : "0");
    const bool handler_started = client_->StartHandler(
            handler_path, database_path_, metrics_path, kCrashURL, annotations,
            {"--no-rate-limit", oversea_arg}, true, false, attachments);

    initialized_ = handler_started && database_;

    if (initialized_) {
        RegisterCrashArtifactPipe();
        // Install the earliest platform-specific hook so guest crash artifacts
        // are captured before the guest transport disappears during crash
        // handling.
#ifdef _WIN32
        g_previous_windows_exception_filter =
                SetUnhandledExceptionFilter(WindowsExceptionFilter);
        dinfo("Windows unhandled exception filter registered!");
        g_previous_sigabrt_handler = signal(SIGABRT, WindowsAbortSignalHandler);
#elif defined(__linux__)
        client_->SetFirstChanceExceptionHandler(
                CrashArtifactFirstChanceHandler);
        dinfo("First chance guest crash artifact handler registered!");
#elif defined(__APPLE__)
        if (!StartMacOSCrashArtifactWorker()) {
            dwarning("Failed to start macOS crash artifact worker.");
        }
        RegisterMacOSSignalHandlers();
#endif
        CrashReporter::get()->initialize();
    }

    const std::string database_path = filePathToLogString(database_path_);
    dinfo("Storing crashdata in: %s, detection is %s for process: %d",
          database_path.c_str(), initialized_ ? "enabled" : "disabled",
          System::get()->getCurrentProcessId());
    return initialized_;
}

// Processes already collected crash reports based on the current consent
// provider policy.
void CrashSystem::uploadEntries() {
    if (!database_ || !initialized_) {
        dinfo("Crash database unavailable, or not initialized, we will not "
              "report any crashes.");
        return;
    }

    const std::string message = filePathToLogString(database_path_);
    dinfo("Storing crashdata in: %s, detection is %s for process: %d",
          message.c_str(), initialized_ ? "enabled" : "disabled",
          System::get()->getCurrentProcessId());

    const auto consent = consent_provider_->consentRequired();
    const bool uploads_enabled = consent == CrashConsent::Consent::ALWAYS;
    if (uploads_enabled) {
        dinfo("Crash reports will be automatically uploaded to: %s", kCrashURL);
        database_->GetSettings()->SetUploadsEnabled(uploads_enabled);
    }

    // Request consent for every report that still needs an upload decision.
    std::vector<crashpad::UUID> reports_to_remove;
    std::vector<CrashReportDatabase::Report> reports;
    std::vector<CrashReportDatabase::Report> pending_reports;
    database_->GetCompletedReports(&reports);
    database_->GetPendingReports(&pending_reports);
    reports.insert(reports.end(), pending_reports.begin(),
                   pending_reports.end());

    for (const auto& report : reports) {
        if (report.uploaded) {
            reports_to_remove.push_back(report.uuid);
            continue;
        }

        const auto action = consent_provider_->requestConsent(report);
        switch (action) {
            case CrashConsent::ReportAction::UPLOAD_REMOVE:
                std::thread([this, report]() {
                    processReport(report);
                }).detach();
                break;
            case CrashConsent::ReportAction::REMOVE:
                dinfo("No consent for crashreport %s, deleting.",
                      report.uuid.ToString().c_str());
                reports_to_remove.push_back(report.uuid);
                break;
            case CrashConsent::ReportAction::UNDECIDED_KEEP:
                dinfo("Failed to get consent, keeping %s for now.",
                      report.id.c_str());
                break;
        }
    }

    for (const auto& report_uuid : reports_to_remove) {
        database_->DeleteReport(report_uuid);
    }
}

// Attempts to upload a report with exponential backoff until it succeeds or
// the retry budget is exhausted.
void CrashSystem::processReport(const CrashReportDatabase::Report& report) {
    using namespace std::chrono_literals;
    constexpr std::array<std::chrono::seconds, 9> kRetryBackoff = {
            0s, 2s, 4s, 8s, 16s, 32s, 64s, 128s, 256s,
    };

    if (!database_) {
        dwarning("Crash database unavailable while uploading report.");
        return;
    }
    if (auto* settings = database_->GetSettings()) {
        settings->SetUploadsEnabled(true);
    }
    database_->RequestUpload(report.uuid);

    // Re-read the report before each retry because Crashpad mutates its local
    // state when a report transitions to or from the pending queue.
    CrashReportDatabase::Report current_report;
    UploadResult status = UploadResult::kRetry;
    for (const auto wait_time : kRetryBackoff) {
        std::this_thread::sleep_for(wait_time);
        const auto lookup_status =
                database_->LookUpCrashReport(report.uuid, &current_report);
        if (lookup_status != CrashReportDatabase::OperationStatus::kNoError) {
            dwarning("Failed to look up crashreport %s before upload.",
                     report.uuid.ToString().c_str());
            return;
        }

        dinfo("Attempting to send crashreport %s to %s",
              current_report.uuid.ToString().c_str(), kCrashURL);
        if (current_report.uploaded) {
            status = UploadResult::kSuccess;
        } else {
            status = ProcessPendingReport(database_.get(), current_report);
        }

        if (status != UploadResult::kRetry) {
            break;
        }
    }

    if (status != UploadResult::kSuccess) {
        dwarning("Failed to send report.");
        return;
    }

    // Reload once more to pick up the remote report id assigned on success.
    if (database_->LookUpCrashReport(report.uuid, &current_report) !=
        CrashReportDatabase::OperationStatus::kNoError) {
        dwarning("Failed to refresh uploaded crashreport %s.",
                 report.uuid.ToString().c_str());
        return;
    }

    if (consent_provider_) {
        consent_provider_->reportCompleted(current_report);
    }
}

LazyInstance<CrashSystem> g_crash_system = LAZY_INSTANCE_INIT;

CrashSystem* CrashSystem::get() {
    return g_crash_system.ptr();
}

// Replaces the consent provider used by the singleton crash system.
bool inject_consent_provider(CrashConsent* provider) {
    auto* const crash_system = CrashSystem::get();
    crash_system->setConsentProvider(provider);
    return crash_system->initialize();
}

}  // namespace crashreport
}  // namespace android

extern "C" {
using android::crashreport::CrashSystem;

// Initializes crash handling for the emulator process.
bool crashhandler_init(int argc, char** argv) {
    if (!System::get()->getEnableCrashReporting()) {
        dinfo("Crashreporting disabled, not reporting crashes.");
        return false;
    }

    if (!CrashSystem::get()->initialize()) {
        return false;
    }
    std::string arguments = "===== Command-line arguments =====\n";
    for (int i = 0; i < argc; i++) {
        arguments += argv[i];
        arguments += ' ';
    }
    arguments += "\n===== Environment =====\n";
    const auto allEnv = System::get()->envGetAll();
    for (const std::string& env : allEnv) {
        arguments += env;
        arguments += '\n';
    }
    android::crashreport::CrashReporter::get()->hangDetector().pause(true);
    return true;
}

// Historical C entry point retained for callers that still link against it.
void upload_crashes(void) {
}
}
