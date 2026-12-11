#include "android/crashreport/CrashArtifactPipe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>

#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "aemu/base/files/PathUtils.h"
#include "aemu/base/logging/CLog.h"
#include "aemu/base/system/Win32UnicodeString.h"
#include "android/base/system/System.h"
#include "android/console.h"
#include "android/utils/path.h"
#include "base/sys_byteorder.h"

namespace android {
namespace crashreport {
namespace {

using android::base::PathUtils;
using android::base::System;

constexpr char kCrashReportPipeService[] = "emucrashdump";
constexpr char kArtifactTransferTimeoutEnv[] =
        "EMU_CRASH_ARTIFACT_TRANSFER_TIMEOUT_MS";
constexpr char kLogcatLinesEnv[] = "EMU_CRASH_LOGCAT_LINES";
constexpr int kDefaultLogcatLines = 15000;
constexpr int kDefaultTransferTimeoutMs = 8000;
constexpr int kAckTimeoutMs = 1000;
constexpr int kMinLogcatLines = 5000;
constexpr int kMaxLogcatLines = 50000;
constexpr int kMinTransferTimeoutMs = 1000;
constexpr int kMaxTransferTimeoutMs = 9000;
constexpr uint32_t kMaxArtifactChunkPayloadBytes = 16 * 1024;

enum class CrashDumpWireType : uint32_t {
    kRequestArtifacts = 1,
    kAck = 2,
    kArtifactBegin = 3,
    kArtifactChunk = 4,
    kArtifactEnd = 5,
    kArtifactError = 6,
};

enum class CrashArtifactKind : uint32_t {
    kUnknown = 0,
    kLogcat = 1,
    kSpruntimeJava = 2,
    kSpruntimeNative = 3,
};

enum CrashArtifactMask : uint32_t {
    kMaskLogcat = 1u << 0,
    kMaskSpruntimeJava = 1u << 1,
    kMaskSpruntimeNative = 1u << 2,
};

enum class CrashAckStatus : uint32_t {
    kAccepted = 1,
    kRejected = 2,
};

enum class CrashArtifactStatus : uint32_t {
    kSucceeded = 1,
    kFailed = 2,
};

enum class CrashArtifactError : uint32_t {
    kUnknown = 1,
    kOpenFailed = 2,
    kCaptureFailed = 3,
};

struct CrashDumpWireMessage {
    // Fixed-size header shared with the guest service. The meaning of
    // artifact_type/value/payload_size depends on |type|.
    uint32_t type;
    uint32_t request_id;
    uint32_t artifact_type;
    uint32_t value;
    uint32_t payload_size;
};

static_assert(sizeof(CrashDumpWireMessage) == sizeof(uint32_t) * 5,
              "Unexpected crash dump wire header size");

struct ArtifactFileState {
    std::string path;
    std::ofstream stream;
    bool transfer_started = false;
    uint32_t expected_size = 0;
    uint32_t received_size = 0;
};

bool fillLocalTime(time_t now, std::tm* local_time) {
#ifdef _WIN32
    return localtime_s(local_time, &now) == 0;
#else
    return localtime_r(&now, local_time) != nullptr;
#endif
}

std::string makeTimestampSuffix() {
    std::tm local_time = {};
    char timestamp[32] = {0};
    const time_t current_time = time(nullptr);
    if (fillLocalTime(current_time, &local_time)) {
        strftime(timestamp, sizeof(timestamp), "%Y%m%d-%H%M%S", &local_time);
    } else {
        snprintf(timestamp, sizeof(timestamp), "%s", "unknown-time");
    }

    return std::string(timestamp);
}

std::string makeRunDirName(const std::string& timestamp_suffix) {
    return std::to_string(System::get()->getCurrentProcessId()) + "-" +
           timestamp_suffix;
}

std::string makeArtifactFileName(std::string_view artifact_name,
                                 std::string_view timestamp_suffix,
                                 std::string_view extension) {
    return std::string(artifact_name) + "-" + std::string(timestamp_suffix) +
           "." + std::string(extension);
}

::base::FilePath toNativeFilePath(const std::string& path) {
    return ::base::FilePath(PathUtils::asUnicodePath(path.c_str()).c_str());
}

void writeTextFile(const std::string& path, std::string_view text, bool append) {
    std::ofstream output(
            PathUtils::asUnicodePath(path.c_str()).c_str(),
            std::ios::out | std::ios::binary |
                    (append ? std::ios::app : std::ios::trunc));
    if (!output.good()) {
        return;
    }
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
}

int parsePositiveEnvInt(const char* key, int fallback) {
    const std::string value = System::get()->envGet(key);
    if (value.empty()) {
        return fallback;
    }

    char* end = nullptr;
    errno = 0;
    const long parsed = std::strtol(value.c_str(), &end, 10);
    if (errno != 0 || end == value.c_str() || *end != '\0' || parsed <= 0 ||
        parsed > std::numeric_limits<int>::max()) {
        return fallback;
    }
    return static_cast<int>(parsed);
}

int logcatLines() {
    const int lines = parsePositiveEnvInt(kLogcatLinesEnv, kDefaultLogcatLines);
    if (lines <= 0) {
        return kDefaultLogcatLines;
    }
    return std::clamp(lines, kMinLogcatLines, kMaxLogcatLines);
}

int transferTimeoutMs() {
    const int timeout_ms = parsePositiveEnvInt(kArtifactTransferTimeoutEnv,
                                               kDefaultTransferTimeoutMs);
    if (timeout_ms <= 0) {
        return kDefaultTransferTimeoutMs;
    }
    return std::clamp(timeout_ms, kMinTransferTimeoutMs, kMaxTransferTimeoutMs);
}

uint32_t maskForKind(CrashArtifactKind kind) {
    switch (kind) {
        case CrashArtifactKind::kLogcat:
            return kMaskLogcat;
        case CrashArtifactKind::kSpruntimeJava:
            return kMaskSpruntimeJava;
        case CrashArtifactKind::kSpruntimeNative:
            return kMaskSpruntimeNative;
        case CrashArtifactKind::kUnknown:
            return 0;
    }
    return 0;
}

const char* artifactKindName(CrashArtifactKind kind) {
    switch (kind) {
        case CrashArtifactKind::kLogcat:
            return "logcat";
        case CrashArtifactKind::kSpruntimeJava:
            return "spruntime_java";
        case CrashArtifactKind::kSpruntimeNative:
            return "spruntime_native";
        case CrashArtifactKind::kUnknown:
            return "unknown";
    }
    return "unknown";
}

// Validates payload framing before the host keeps buffering more bytes for a
// message. Control messages never carry a payload. Only chunk messages may
// include payload bytes, and the host keeps the limit aligned with the guest's
// configured chunk size.
bool isValidPayloadSizeForType(CrashDumpWireType type, uint32_t payload_size) {
    switch (type) {
        case CrashDumpWireType::kArtifactChunk:
            return payload_size > 0 &&
                   payload_size <= kMaxArtifactChunkPayloadBytes;
        case CrashDumpWireType::kRequestArtifacts:
        case CrashDumpWireType::kAck:
        case CrashDumpWireType::kArtifactBegin:
        case CrashDumpWireType::kArtifactEnd:
        case CrashDumpWireType::kArtifactError:
            return payload_size == 0;
    }
    return false;
}

// Owns the host-side crash artifact request lifecycle: prepare attachment
// files, request guest artifacts during a crash, parse the wire stream, and
// write each artifact into its final host attachment.
class CrashArtifactPipeState {
public:
    void prepareAttachmentFiles(std::vector<::base::FilePath>* attachments) {
        if (!attachments) {
            return;
        }

        const std::string temp_dir = System::get()->getTempDir();
        std::lock_guard<std::mutex> lock(mutex_);
        upload_root_dir_ = android::base::pj(temp_dir, "upload_files");
        run_timestamp_ = makeTimestampSuffix();
        upload_dir_ = android::base::pj(upload_root_dir_,
                                        makeRunDirName(run_timestamp_));
        if (path_mkdir_if_needed(upload_root_dir_.c_str(), 0755) != 0 ||
            path_mkdir_if_needed(upload_dir_.c_str(), 0755) != 0) {
            upload_root_dir_.clear();
            upload_dir_ = temp_dir;
        }
        transfer_timeout_ms_ = transferTimeoutMs();
        logcat_lines_ = logcatLines();
        artifact_mask_ = kMaskLogcat | kMaskSpruntimeNative;

        // Keep stable host-side file slots for all artifact kinds. The active
        // request mask decides which ones are actually requested and attached.
        logcat_.path = android::base::pj(
                upload_dir_,
                makeArtifactFileName("logcat", run_timestamp_, "log"));
        java_.path = android::base::pj(
                upload_dir_,
                makeArtifactFileName("java", run_timestamp_, "txt"));
        native_.path = android::base::pj(
                upload_dir_,
                makeArtifactFileName("native", run_timestamp_, "txt"));
        state_path_ = android::base::pj(
                upload_dir_,
                makeArtifactFileName("state", run_timestamp_, "txt"));

        writeFailureFilesLocked("guest crash artifact not collected");
        writeTextFile(state_path_, "", false);
        if (isArtifactEnabled(CrashArtifactKind::kLogcat)) {
            attachments->push_back(toNativeFilePath(logcat_.path));
        }
        if (isArtifactEnabled(CrashArtifactKind::kSpruntimeJava)) {
            attachments->push_back(toNativeFilePath(java_.path));
        }
        if (isArtifactEnabled(CrashArtifactKind::kSpruntimeNative)) {
            attachments->push_back(toNativeFilePath(native_.path));
        }
        attachments->push_back(toNativeFilePath(state_path_));
    }

    void registerGuestCallback() {
        auto* const console_agents = getConsoleAgents();
        if (!console_agents || !console_agents->picopipe) {
            return;
        }
        console_agents->picopipe->setEnabled(true);
        console_agents->picopipe->registerGuestPicoemuCallback(
                kCrashReportPipeService, &OnGuestMessageThunk, this);
    }

    bool requestArtifactsBestEffort() {
        bool expected = false;
        if (!in_flight_.compare_exchange_strong(expected, true)) {
            return false;
        }
        struct RequestGuard {
            explicit RequestGuard(std::atomic<bool>* flag) : flag_(flag) {}
            ~RequestGuard() {
                if (flag_) {
                    flag_->store(false, std::memory_order_release);
                }
            }
            std::atomic<bool>* flag_ = nullptr;
        };
        RequestGuard guard(&in_flight_);

        auto* const console_agents = getConsoleAgents();
        if (!console_agents || !console_agents->picopipe) {
            failAllArtifacts("guest crash pipe unavailable");
            return false;
        }

        const uint32_t request_id = next_request_id_.fetch_add(1) + 1;
        resetRequestState(request_id);

        CrashDumpWireMessage request = {};
        request.type = ::base::HostToNet32(
                static_cast<uint32_t>(CrashDumpWireType::kRequestArtifacts));
        request.request_id = ::base::HostToNet32(request_id);
        request.value = ::base::HostToNet32(artifact_mask_);
        request.payload_size = ::base::HostToNet32(
                static_cast<uint32_t>(logcat_lines_));
        console_agents->picopipe->sendGuestPicoemuContents(
                kCrashReportPipeService,
                reinterpret_cast<const uint8_t*>(&request), sizeof(request));
        appendState("sent request");

        waitForAckOrTimeout();

        if (!ack_received_.load(std::memory_order_acquire)) {
            finishRequest();
            return false;
        }

        if (!ack_success_.load(std::memory_order_acquire)) {
            failPendingArtifacts("guest crash artifact request rejected");
            finishRequest();
            return false;
        }

        waitForArtifactsOrTimeout();
        finishRequest();
        return success_mask_.load(std::memory_order_acquire) != 0;
    }

private:
    bool isArtifactEnabled(CrashArtifactKind kind) const {
        return (artifact_mask_ & maskForKind(kind)) != 0;
    }

    bool ensureUploadDirsLocked() {
        if (!upload_root_dir_.empty() &&
            path_mkdir_if_needed(upload_root_dir_.c_str(), 0755) != 0) {
            return false;
        }
        if (!upload_dir_.empty() &&
            path_mkdir_if_needed(upload_dir_.c_str(), 0755) != 0) {
            return false;
        }
        return true;
    }

    void appendState(std::string_view line) {
        std::lock_guard<std::mutex> lock(mutex_);
        appendStateLocked(line);
    }

    void appendStateLocked(std::string_view line) {
        if (state_path_.empty()) {
            return;
        }
        std::string formatted(line);
        formatted.push_back('\n');
        // Keep the state file open for the lifetime of a request so progress
        // updates do not pay the reopen cost for every line.
        if (state_stream_.is_open()) {
            state_stream_.write(formatted.data(),
                                static_cast<std::streamsize>(formatted.size()));
            state_stream_.flush();
            return;
        }
        writeTextFile(state_path_, formatted, true);
    }

    static void OnGuestMessageThunk(void* opaque,
                                    const uint8_t* buf,
                                    size_t size) {
        static_cast<CrashArtifactPipeState*>(opaque)->onGuestMessage(buf, size);
    }

    void onGuestMessage(const uint8_t* buf, size_t size) {
        if (!buf || size == 0) {
            return;
        }
        // The pico pipe callback boundary is not a message boundary, so append
        // into the receive buffer and parse complete frames incrementally.
        size_t consumed = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            rx_buffer_.insert(rx_buffer_.end(), buf, buf + size);
            while (processNextBufferedMessageLocked(&consumed)) {
            }
            if (consumed > 0) {
                rx_buffer_.erase(rx_buffer_.begin(), rx_buffer_.begin() + consumed);
            }
        }
    }

    void notifyStateChanged() {
        state_changed_.notify_all();
    }

    bool isRequestCompleteLocked() const {
        return (completed_mask_.load(std::memory_order_acquire) & artifact_mask_) ==
               artifact_mask_;
    }

    void waitForAckOrTimeout() {
        // Wait for the guest to accept or reject the request before waiting on
        // any artifact data. This keeps timeout reporting specific.
        std::unique_lock<std::mutex> lock(mutex_);
        const auto ack_deadline =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(kAckTimeoutMs);
        if (!state_changed_.wait_until(lock, ack_deadline, [this]() {
                return ack_received_.load(std::memory_order_acquire);
            })) {
            failPendingArtifactsLocked("guest crash artifact ack timed out");
        }
    }

    void waitForArtifactsOrTimeout() {
        // Once the request is accepted, keep draining callback-delivered data
        // until every requested artifact reaches End or Error.
        std::unique_lock<std::mutex> lock(mutex_);
        const auto transfer_deadline =
                std::chrono::steady_clock::now() +
                std::chrono::milliseconds(transfer_timeout_ms_);
        (void)state_changed_.wait_until(lock, transfer_deadline, [this]() {
            return isRequestCompleteLocked();
        });
        if (!isRequestCompleteLocked()) {
            failPendingArtifactsLocked("guest crash artifact transfer timed out");
        }
    }

    void finishRequest() {
        closeAllOpenFiles();
        appendState("request finished");
        std::lock_guard<std::mutex> lock(mutex_);
        closeStateFileLocked();
    }

    void onArtifactBegin(const CrashDumpWireMessage& header) {
        const CrashArtifactKind kind = static_cast<CrashArtifactKind>(
                ::base::NetToHost32(header.artifact_type));
        ArtifactFileState* const file = fileForArtifact(kind);
        if (!file) {
            return;
        }
        if (file->transfer_started ||
            (completed_mask_.load(std::memory_order_acquire) & maskForKind(kind)) !=
                    0) {
            failArtifactLocked(kind, "received duplicate artifact begin");
            return;
        }

        closeFileLocked(file);
        resetTransferStateLocked(file);
        file->expected_size = ::base::NetToHost32(header.value);
        if (!ensureUploadDirsLocked()) {
            appendStateLocked("failed: unable to recreate upload directory");
            failArtifactLocked(artifactKindForFile(file),
                               "failed to recreate upload directory");
            return;
        }
        file->stream.open(PathUtils::asUnicodePath(file->path.c_str()).c_str(),
                          std::ios::out | std::ios::trunc | std::ios::binary);
        if (!file->stream.is_open()) {
            failArtifactLocked(artifactKindForFile(file),
                               "failed to open host attachment file");
            return;
        }
        file->transfer_started = true;
    }

    void onArtifactChunk(const CrashDumpWireMessage& header,
                         const uint8_t* payload,
                         size_t payload_size) {
        const CrashArtifactKind kind = static_cast<CrashArtifactKind>(
                ::base::NetToHost32(header.artifact_type));
        const uint32_t expected_payload_size =
                ::base::NetToHost32(header.payload_size);
        if (payload_size < expected_payload_size) {
            failArtifactLocked(kind, "guest artifact chunk payload truncated");
            return;
        }

        ArtifactFileState* const file = fileForArtifact(kind);
        if (!file) {
            return;
        }

        if (!file->transfer_started || !file->stream.is_open()) {
            failArtifactLocked(artifactKindForFile(file),
                               "received artifact chunk before begin");
            return;
        }
        if (expected_payload_size == 0) {
            return;
        }
        if (file->received_size + expected_payload_size > file->expected_size) {
            failArtifactLocked(artifactKindForFile(file),
                               "guest artifact payload exceeded expected size");
            return;
        }
        file->stream.write(reinterpret_cast<const char*>(payload),
                           static_cast<std::streamsize>(expected_payload_size));
        if (!file->stream.good()) {
            failArtifactLocked(artifactKindForFile(file),
                               "failed writing guest artifact attachment");
            return;
        }
        file->received_size += expected_payload_size;
    }

    void onArtifactEnd(const CrashDumpWireMessage& header) {
        const CrashArtifactKind kind = static_cast<CrashArtifactKind>(
                ::base::NetToHost32(header.artifact_type));
        ArtifactFileState* const file = fileForArtifact(kind);
        if (!file) {
            return;
        }

        const bool succeeded =
                ::base::NetToHost32(header.value) ==
                static_cast<uint32_t>(CrashArtifactStatus::kSucceeded);
        if (!file->transfer_started) {
            failArtifactLocked(kind, "received artifact end before begin");
            return;
        }

        closeFileLocked(file);
        if (!succeeded) {
            failArtifactLocked(kind, "guest artifact transfer failed");
            return;
        }
        if (file->received_size != file->expected_size) {
            failArtifactLocked(kind, "guest artifact size mismatch");
            return;
        }

        completed_mask_.fetch_or(maskForKind(kind), std::memory_order_release);
        success_mask_.fetch_or(maskForKind(kind), std::memory_order_release);
        resetTransferStateLocked(file);
        notifyStateChanged();
    }

    void onArtifactError(const CrashDumpWireMessage& header) {
        const CrashArtifactKind kind = static_cast<CrashArtifactKind>(
                ::base::NetToHost32(header.artifact_type));
        ArtifactFileState* const file = fileForArtifact(kind);
        if (!file) {
            return;
        }

        failArtifactLocked(kind, artifactErrorMessage(header));
    }

    void resetRequestState(uint32_t request_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        active_request_id_.store(request_id, std::memory_order_release);
        ack_received_.store(false, std::memory_order_release);
        ack_success_.store(false, std::memory_order_release);
        completed_mask_.store(0, std::memory_order_release);
        success_mask_.store(0, std::memory_order_release);
        rx_buffer_.clear();
        closeAllOpenFilesLocked();
        closeStateFileLocked();
        resetTransferStateLocked(&logcat_);
        resetTransferStateLocked(&java_);
        resetTransferStateLocked(&native_);
        if (!ensureUploadDirsLocked()) {
            appendStateLocked("failed: unable to recreate upload directory");
            failPendingArtifactsLocked("failed to recreate upload directory");
            return;
        }
        writeFailureFilesLocked("guest crash artifact not collected");
        if (!state_path_.empty()) {
            state_stream_.open(PathUtils::asUnicodePath(state_path_.c_str()).c_str(),
                               std::ios::out | std::ios::trunc | std::ios::binary);
        }
        appendStateLocked("request initialized");
        appendStateLocked(std::string("request_id=") + std::to_string(request_id));
        appendStateLocked(std::string("logcat_lines=") +
                          std::to_string(logcat_lines_));
        appendStateLocked(std::string("transfer_timeout_ms=") +
                          std::to_string(transfer_timeout_ms_));
        appendStateLocked(std::string("artifact_mask=") +
                          std::to_string(artifact_mask_));
    }

    void failAllArtifacts(std::string_view message) {
        std::lock_guard<std::mutex> lock(mutex_);
        failAllArtifactsLocked(message);
    }

    void failAllArtifactsLocked(std::string_view message) {
        closeAllOpenFilesLocked();
        resetTransferStateLocked(&logcat_);
        resetTransferStateLocked(&java_);
        resetTransferStateLocked(&native_);
        writeFailureFilesLocked(message);
        appendStateLocked(std::string("failed: ") + std::string(message));
        notifyStateChanged();
    }

    void failPendingArtifacts(std::string_view message) {
        std::lock_guard<std::mutex> lock(mutex_);
        failPendingArtifactsLocked(message);
    }

    void failPendingArtifactsLocked(std::string_view message) {
        appendStateLocked(std::string("failed: ") + std::string(message));
        const uint32_t completed = completed_mask_.load(std::memory_order_acquire);
        if (isArtifactEnabled(CrashArtifactKind::kLogcat) &&
            (completed & kMaskLogcat) == 0) {
            failArtifactLocked(CrashArtifactKind::kLogcat, message);
        }
        if (isArtifactEnabled(CrashArtifactKind::kSpruntimeJava) &&
            (completed & kMaskSpruntimeJava) == 0) {
            failArtifactLocked(CrashArtifactKind::kSpruntimeJava, message);
        }
        if (isArtifactEnabled(CrashArtifactKind::kSpruntimeNative) &&
            (completed & kMaskSpruntimeNative) == 0) {
            failArtifactLocked(CrashArtifactKind::kSpruntimeNative, message);
        }
    }

    void writeFailureFile(CrashArtifactKind kind, std::string_view message) {
        std::string formatted(message);
        formatted.push_back('\n');
        ArtifactFileState* const file = fileForArtifact(kind);
        if (!file) {
            return;
        }
        writeTextFile(file->path, formatted, false);
    }

    void writeFailureFilesLocked(std::string_view message) {
        std::string formatted(message);
        formatted.push_back('\n');
        if (isArtifactEnabled(CrashArtifactKind::kLogcat)) {
            writeTextFile(logcat_.path, formatted, false);
        }
        if (isArtifactEnabled(CrashArtifactKind::kSpruntimeJava)) {
            writeTextFile(java_.path, formatted, false);
        }
        if (isArtifactEnabled(CrashArtifactKind::kSpruntimeNative)) {
            writeTextFile(native_.path, formatted, false);
        }
    }

    ArtifactFileState* fileForArtifact(CrashArtifactKind kind) {
        switch (kind) {
            case CrashArtifactKind::kLogcat:
                return &logcat_;
            case CrashArtifactKind::kSpruntimeJava:
                return &java_;
            case CrashArtifactKind::kSpruntimeNative:
                return &native_;
            case CrashArtifactKind::kUnknown:
                return nullptr;
        }
        return nullptr;
    }

    void closeAllOpenFiles() {
        std::lock_guard<std::mutex> lock(mutex_);
        closeAllOpenFilesLocked();
    }

    void closeAllOpenFilesLocked() {
        closeFileLocked(&logcat_);
        closeFileLocked(&java_);
        closeFileLocked(&native_);
    }

    void closeStateFileLocked() {
        if (state_stream_.is_open()) {
            state_stream_.close();
        }
    }

    void closeFileLocked(ArtifactFileState* state) {
        if (state && state->stream.is_open()) {
            state->stream.close();
        }
    }

    // The pico pipe callback can split or coalesce protocol frames. Buffer the
    // incoming bytes and only dispatch a message once both header and payload
    // are fully available.
    bool processNextBufferedMessageLocked(size_t* consumed) {
        const size_t available = rx_buffer_.size() - *consumed;
        if (available < sizeof(CrashDumpWireMessage)) {
            return false;
        }

        CrashDumpWireMessage header = {};
        memcpy(&header, rx_buffer_.data() + *consumed, sizeof(header));
        const auto type =
                static_cast<CrashDumpWireType>(::base::NetToHost32(header.type));
        const uint32_t payload_size = ::base::NetToHost32(header.payload_size);
        if (!isValidPayloadSizeForType(type, payload_size)) {
            failAllArtifactsLocked("guest artifact payload size invalid");
            rx_buffer_.clear();
            *consumed = 0;
            return false;
        }
        const size_t message_size =
                sizeof(CrashDumpWireMessage) + static_cast<size_t>(payload_size);
        if (available < message_size) {
            return false;
        }

        processMessageLocked(header,
                             rx_buffer_.data() + *consumed +
                                     sizeof(CrashDumpWireMessage),
                             payload_size);
        *consumed += message_size;
        return *consumed < rx_buffer_.size();
    }

    void processMessageLocked(const CrashDumpWireMessage& header,
                              const uint8_t* payload,
                              size_t payload_size) {
        const auto type = static_cast<CrashDumpWireType>(
                ::base::NetToHost32(header.type));
        const uint32_t request_id = ::base::NetToHost32(header.request_id);
        if (request_id == 0 ||
            request_id != active_request_id_.load(std::memory_order_acquire)) {
            return;
        }

        switch (type) {
            case CrashDumpWireType::kAck:
                appendStateLocked("received ack");
                ack_received_.store(true, std::memory_order_release);
                {
                    const bool accepted =
                            ::base::NetToHost32(header.value) ==
                            static_cast<uint32_t>(CrashAckStatus::kAccepted);
                    ack_success_.store(accepted, std::memory_order_release);
                    appendStateLocked(accepted ? "ack accepted" : "ack rejected");
                }
                notifyStateChanged();
                return;

            case CrashDumpWireType::kArtifactBegin:
                appendStateLocked(
                        std::string("received artifact begin: ") +
                        artifactKindName(static_cast<CrashArtifactKind>(
                                ::base::NetToHost32(header.artifact_type))) +
                        " expected_size=" +
                        std::to_string(::base::NetToHost32(header.value)));
                onArtifactBegin(header);
                return;

            case CrashDumpWireType::kArtifactChunk:
                onArtifactChunk(header, payload, payload_size);
                return;

            case CrashDumpWireType::kArtifactEnd:
                appendStateLocked(
                        std::string("received artifact end: ") +
                        artifactKindName(static_cast<CrashArtifactKind>(
                                ::base::NetToHost32(header.artifact_type))) +
                        " status=" +
                        std::to_string(::base::NetToHost32(header.value)));
                onArtifactEnd(header);
                return;

            case CrashDumpWireType::kArtifactError:
                appendStateLocked(
                        std::string("received artifact error: ") +
                        artifactKindName(static_cast<CrashArtifactKind>(
                                ::base::NetToHost32(header.artifact_type))) +
                        " error=" + artifactErrorMessage(header));
                onArtifactError(header);
                return;

            case CrashDumpWireType::kRequestArtifacts:
                return;
        }
    }

    void resetTransferStateLocked(ArtifactFileState* state) {
        if (!state) {
            return;
        }
        state->transfer_started = false;
        state->expected_size = 0;
        state->received_size = 0;
    }

    void failArtifactLocked(CrashArtifactKind kind, std::string_view message) {
        ArtifactFileState* const state = fileForArtifact(kind);
        if (!state) {
            return;
        }
        closeFileLocked(state);
        resetTransferStateLocked(state);
        const uint32_t mask = maskForKind(kind);
        completed_mask_.fetch_or(mask, std::memory_order_release);
        success_mask_.fetch_and(~mask, std::memory_order_release);
        writeFailureFile(kind, message);
        notifyStateChanged();
    }

    CrashArtifactKind artifactKindForFile(const ArtifactFileState* file) const {
        if (file == &logcat_) {
            return CrashArtifactKind::kLogcat;
        }
        if (file == &java_) {
            return CrashArtifactKind::kSpruntimeJava;
        }
        if (file == &native_) {
            return CrashArtifactKind::kSpruntimeNative;
        }
        return CrashArtifactKind::kUnknown;
    }

    std::string artifactErrorMessage(const CrashDumpWireMessage& header) const {
        switch (static_cast<CrashArtifactError>(
                ::base::NetToHost32(header.value))) {
            case CrashArtifactError::kOpenFailed:
                return "guest artifact open failed";
            case CrashArtifactError::kCaptureFailed:
                return "guest artifact capture failed";
            case CrashArtifactError::kUnknown:
                return "guest artifact generation failed";
        }
        return "guest artifact generation failed";
    }

    std::mutex mutex_;
    std::condition_variable state_changed_;
    ArtifactFileState logcat_;
    ArtifactFileState java_;
    ArtifactFileState native_;
    std::ofstream state_stream_;
    std::string state_path_;
    std::string upload_root_dir_;
    std::string upload_dir_;
    std::string run_timestamp_;
    uint32_t artifact_mask_ = kMaskLogcat | kMaskSpruntimeNative;
    int transfer_timeout_ms_ = kDefaultTransferTimeoutMs;
    int logcat_lines_ = kDefaultLogcatLines;
    std::atomic<uint32_t> next_request_id_{0};
    std::atomic<uint32_t> active_request_id_{0};
    std::atomic<bool> in_flight_{false};
    std::atomic<bool> ack_received_{false};
    std::atomic<bool> ack_success_{false};
    std::atomic<uint32_t> completed_mask_{0};
    std::atomic<uint32_t> success_mask_{0};
    std::vector<uint8_t> rx_buffer_;
};

CrashArtifactPipeState& crashArtifactPipe() {
    static CrashArtifactPipeState s_pipe;
    return s_pipe;
}

}  // namespace

void PrepareCrashArtifactAttachments(std::vector<::base::FilePath>* attachments) {
    crashArtifactPipe().prepareAttachmentFiles(attachments);
}

void RegisterCrashArtifactPipe() {
    crashArtifactPipe().registerGuestCallback();
}

bool CaptureCrashArtifactsBestEffort() {
    return crashArtifactPipe().requestArtifactsBestEffort();
}

}  // namespace crashreport
}  // namespace android
