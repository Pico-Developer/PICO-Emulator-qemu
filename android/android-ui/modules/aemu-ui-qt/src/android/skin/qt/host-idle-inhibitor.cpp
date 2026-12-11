#include "android/skin/qt/host-idle-inhibitor.h"

#include "aemu/base/logging/Log.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <powrprof.h>
#endif

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dispatch/dispatch.h>
#include <chrono>
#include <mutex>
#include <vector>
#endif

#if defined(__APPLE__) || defined(_WIN32)
#include <algorithm>

#include <QtCore/QDateTime>
#include <QtCore/QtGlobal>

static constexpr qint64 kDefaultHostUserActivityIntervalMs = 10000;
static constexpr qint64 kHostUserActivityMinIntervalMs = 5000;
static constexpr qint64 kHostUserActivityIntervalPercent = 80;
#endif

#ifdef __APPLE__
static constexpr CFTimeInterval kDefaultMacSleepLeaseSeconds = 5 * 60;
static constexpr int64_t kMacAssertionRetryIntervalMs = 1000;
static IOPMAssertionID sDisplaySleepAssertionId = kIOPMNullAssertionID;
static IOPMAssertionID sSystemSleepAssertionId = kIOPMNullAssertionID;
static IOPMAssertionID sUserActivityAssertionId = kIOPMNullAssertionID;
static qint64 sLastMacUserActivityPulseMs = 0;
static qint64 sMacUserActivityPulseIntervalMs =
        kDefaultHostUserActivityIntervalMs;
static CFTimeInterval sMacDisplaySleepLeaseSeconds =
        kDefaultMacSleepLeaseSeconds;
static CFTimeInterval sMacSystemSleepLeaseSeconds =
        kDefaultMacSleepLeaseSeconds;
static bool sMacPowerSettingsLoaded = false;
static bool sDisplaySleepAssertionIsLease = false;
static bool sSystemSleepAssertionIsLease = false;
// The retry callback must never recreate leases after stop(), nor after hands
// return and active assertions replace inactive leases.
enum class MacIdleInhibitionMode {
    Released,
    Active,
    InactiveLease,
};
static MacIdleInhibitionMode sMacIdleInhibitionMode =
        MacIdleInhibitionMode::Released;
using MacRetryClock = std::chrono::steady_clock;
// A failed lease creation retains the original inactive-transition deadline.
// Retries consume only its remaining duration, never renew the full lease.
static bool sPendingDisplaySleepLease = false;
static bool sPendingSystemSleepLease = false;
static MacRetryClock::time_point sDisplaySleepLeaseDeadline;
static MacRetryClock::time_point sSystemSleepLeaseDeadline;
// At most one main-queue retry callback may be pending at a time.
static bool sMacRetryScheduled = false;
struct PendingMacAssertion {
    IOPMAssertionID id;
    CFTimeInterval timeoutSeconds;
    const char* name;
};
static std::vector<PendingMacAssertion> sPendingMacAssertions;
// Serializes callbacks, capture-thread state transitions, and stop() cleanup.
static std::mutex sMacIdleInhibitionMutex;

static void retryPendingMacWork(void*);

static bool hasPendingMacWork() {
    return !sPendingMacAssertions.empty() || sPendingDisplaySleepLease ||
           sPendingSystemSleepLease;
}

static void scheduleMacRetryLocked() {
    if (sMacRetryScheduled || !hasPendingMacWork()) {
        return;
    }
    sMacRetryScheduled = true;
    // dispatch_after_f needs a C callback; retryPendingMacWork takes the same
    // mutex before touching any assertion state.
    dispatch_after_f(
            dispatch_time(DISPATCH_TIME_NOW,
                          kMacAssertionRetryIntervalMs * NSEC_PER_MSEC),
            dispatch_get_main_queue(), nullptr, retryPendingMacWork);
}
#endif

#ifdef _WIN32
static qint64 sLastHostWakePulseMs = 0;
static qint64 sHostUserActivityIntervalMs = kDefaultHostUserActivityIntervalMs;
static bool sPowerSettingsLoaded = false;
#endif

#ifdef __APPLE__
static int intValueFromDictionary(CFDictionaryRef dictionary, CFStringRef key) {
    if (!dictionary || !key) {
        return -1;
    }
    CFTypeRef value = CFDictionaryGetValue(dictionary, key);
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID()) {
        return -1;
    }
    int intValue = -1;
    if (!CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType,
                          &intValue)) {
        return -1;
    }
    return intValue;
}

static int powerTimerMinutesFromProfile(CFDictionaryRef settings,
                                        CFStringRef profileKey,
                                        CFStringRef timerKey) {
    if (!settings || !profileKey) {
        return -1;
    }
    CFTypeRef profile = CFDictionaryGetValue(settings, profileKey);
    if (!profile || CFGetTypeID(profile) != CFDictionaryGetTypeID()) {
        return -1;
    }
    return intValueFromDictionary(static_cast<CFDictionaryRef>(profile),
                                  timerKey);
}

static int shortestPositivePowerTimerMinutes(int acMinutes,
                                             int batteryMinutes) {
    if (acMinutes <= 0) {
        return batteryMinutes;
    }
    if (batteryMinutes <= 0) {
        return acMinutes;
    }
    return std::min(acMinutes, batteryMinutes);
}

// Load the system power-management plist so the caller can read the active
// display and system sleep timers. The caller owns the returned dictionary and
// must CFRelease() it; invalid or unreadable plist data returns nullptr.
static CFDictionaryRef copyMacPowerManagementSettings() {
    CFURLRef url = CFURLCreateWithFileSystemPath(
            kCFAllocatorDefault,
            CFSTR("/Library/Preferences/com.apple.PowerManagement.plist"),
            kCFURLPOSIXPathStyle,
            false);
    if (!url) {
        return nullptr;
    }
    CFReadStreamRef stream = CFReadStreamCreateWithFile(kCFAllocatorDefault, url);
    CFRelease(url);
    if (!stream || !CFReadStreamOpen(stream)) {
        if (stream) {
            CFRelease(stream);
        }
        return nullptr;
    }
    CFPropertyListRef properties = CFPropertyListCreateWithStream(
            kCFAllocatorDefault, stream, 0, kCFPropertyListImmutable, nullptr,
            nullptr);
    CFReadStreamClose(stream);
    CFRelease(stream);
    if (!properties || CFGetTypeID(properties) != CFDictionaryGetTypeID()) {
        if (properties) {
            CFRelease(properties);
        }
        return nullptr;
    }
    return static_cast<CFDictionaryRef>(properties);
}

// Initialize the cached UserActivity interval and inactive display/system
// lease durations from the corresponding macOS power-management timers.
static void loadMacPowerSettings() {
    CFDictionaryRef settings = copyMacPowerManagementSettings();
    if (!settings) {
        dinfo("host-idle-inhibitor: use default system lease=%llds and user activity interval=%lldms, mac power settings unavailable",
              static_cast<long long>(kDefaultMacSleepLeaseSeconds),
              static_cast<long long>(kDefaultHostUserActivityIntervalMs));
        return;
    }
    const int acDisplayMinutes = powerTimerMinutesFromProfile(
            settings, CFSTR("AC Power"), CFSTR("Display Sleep Timer"));
    const int batteryDisplayMinutes = powerTimerMinutesFromProfile(
            settings, CFSTR("Battery Power"), CFSTR("Display Sleep Timer"));
    const int acSystemMinutes = powerTimerMinutesFromProfile(
            settings, CFSTR("AC Power"), CFSTR("System Sleep Timer"));
    const int batterySystemMinutes = powerTimerMinutesFromProfile(
            settings, CFSTR("Battery Power"), CFSTR("System Sleep Timer"));
    CFRelease(settings);

    const int displayMinutes = shortestPositivePowerTimerMinutes(
            acDisplayMinutes, batteryDisplayMinutes);
    if (displayMinutes > 0) {
        sMacUserActivityPulseIntervalMs =
                std::max(kHostUserActivityMinIntervalMs,
                         static_cast<qint64>(displayMinutes) * 60 * 1000 *
                                 kHostUserActivityIntervalPercent / 100);
        sMacDisplaySleepLeaseSeconds = displayMinutes * 60;
    }
    const int systemMinutes = shortestPositivePowerTimerMinutes(
            acSystemMinutes, batterySystemMinutes);
    if (systemMinutes > 0) {
        sMacSystemSleepLeaseSeconds = systemMinutes * 60;
    }
    dinfo("host-idle-inhibitor: mac display ac=%dmin battery=%dmin interval=%lldms display_lease=%llds system ac=%dmin battery=%dmin system_lease=%llds",
          acDisplayMinutes, batteryDisplayMinutes,
          static_cast<long long>(sMacUserActivityPulseIntervalMs),
          static_cast<long long>(sMacDisplaySleepLeaseSeconds),
          acSystemMinutes, batterySystemMinutes,
          static_cast<long long>(sMacSystemSleepLeaseSeconds));
}

static void ensureMacPowerSettingsLoaded() {
    if (!sMacPowerSettingsLoaded) {
        sMacPowerSettingsLoaded = true;
        loadMacPowerSettings();
    }
}

static bool releaseMacAssertionOrArmTimeout(IOPMAssertionID assertionId,
                                            bool isLease,
                                            CFTimeInterval timeoutSeconds,
                                            const char* assertionName) {
    const IOReturn releaseResult = IOPMAssertionRelease(assertionId);
    // A lease already has a finite lifetime. Do not retain it in the retry
    // queue merely because its explicit release failed.
    if (releaseResult == kIOReturnSuccess ||
        releaseResult == kIOReturnNotFound || isLease) {
        return true;
    }

    // Preserve the finite-lifetime invariant if a non-expiring assertion
    // cannot be released immediately.
    CFNumberRef timeout = CFNumberCreate(
            kCFAllocatorDefault, kCFNumberDoubleType, &timeoutSeconds);
    if (!timeout) {
        dinfo("host-idle-inhibitor: failed to allocate %s fallback timeout",
              assertionName);
        return false;
    }
    const IOReturn actionResult = IOPMAssertionSetProperty(
            assertionId, kIOPMAssertionTimeoutActionKey,
            kIOPMAssertionTimeoutActionRelease);
    if (actionResult != kIOReturnSuccess) {
        CFRelease(timeout);
        dinfo("host-idle-inhibitor: failed to release or set timeout action for %s assertion id=%u release_ret=0x%x action_ret=0x%x",
              assertionName, assertionId, releaseResult, actionResult);
        return false;
    }
    const IOReturn timeoutResult = IOPMAssertionSetProperty(
            assertionId, kIOPMAssertionTimeoutKey, timeout);
    CFRelease(timeout);
    if (timeoutResult == kIOReturnSuccess) {
        dinfo("host-idle-inhibitor: release %s assertion failed ret=0x%x; armed fallback timeout=%llds action_ret=0x%x",
              assertionName, releaseResult,
              static_cast<long long>(timeoutSeconds), actionResult);
        return true;
    }
    dinfo("host-idle-inhibitor: failed to release or set timeout for %s assertion id=%u release_ret=0x%x timeout_ret=0x%x",
          assertionName, assertionId, releaseResult, timeoutResult);
    return false;
}

static void rememberPendingMacAssertion(IOPMAssertionID assertionId,
                                        CFTimeInterval timeoutSeconds,
                                        const char* assertionName) {
    const auto existing = std::find_if(
            sPendingMacAssertions.begin(), sPendingMacAssertions.end(),
            [assertionId](const PendingMacAssertion& pending) {
                return pending.id == assertionId;
            });
    if (existing == sPendingMacAssertions.end()) {
        sPendingMacAssertions.push_back(
                {assertionId, timeoutSeconds, assertionName});
    }
    // This helper is called while sMacIdleInhibitionMutex is held.
    scheduleMacRetryLocked();
}

static void retryPendingMacAssertions() {
    auto pending = sPendingMacAssertions.begin();
    while (pending != sPendingMacAssertions.end()) {
        if (releaseMacAssertionOrArmTimeout(
                    pending->id, false, pending->timeoutSeconds,
                    pending->name)) {
            pending = sPendingMacAssertions.erase(pending);
        } else {
            ++pending;
        }
    }
}

static void releaseMacSystemSleepAssertion() {
    if (sSystemSleepAssertionId == kIOPMNullAssertionID) {
        return;
    }
    const IOPMAssertionID assertionId = sSystemSleepAssertionId;
    const bool wasLease = sSystemSleepAssertionIsLease;
    if (!releaseMacAssertionOrArmTimeout(
                assertionId, wasLease,
                sMacSystemSleepLeaseSeconds, "system sleep")) {
        rememberPendingMacAssertion(assertionId, sMacSystemSleepLeaseSeconds,
                                    "pending system sleep");
    }
    // Clear the current slot even on failure: the pending queue owns retries
    // for this old ID, while a later active/lease transition may create a new ID.
    sSystemSleepAssertionId = kIOPMNullAssertionID;
    sSystemSleepAssertionIsLease = false;
}

// While a hand is present, hold a non-expiring system-sleep assertion. If the
// current ID is an inactive timeout lease, replace it without a gap in coverage.
static bool ensureMacSystemSleepAssertion() {
    if (sSystemSleepAssertionId != kIOPMNullAssertionID &&
        !sSystemSleepAssertionIsLease) {
        return true;
    }

    IOPMAssertionID assertionId = kIOPMNullAssertionID;
    const IOReturn result = IOPMAssertionCreateWithName(
            kIOPMAssertPreventUserIdleSystemSleep,
            kIOPMAssertionLevelOn,
            CFSTR("PICO emulator hand tracking active"),
            &assertionId);
    if (result != kIOReturnSuccess) {
        dinfo("host-idle-inhibitor: failed to create system sleep assertion ret=0x%x",
              result);
        return false;
    }

    const IOPMAssertionID previousAssertionId = sSystemSleepAssertionId;
    const bool previousAssertionWasLease = sSystemSleepAssertionIsLease;
    sSystemSleepAssertionId = assertionId;
    sSystemSleepAssertionIsLease = false;
    if (previousAssertionId != kIOPMNullAssertionID &&
        !releaseMacAssertionOrArmTimeout(
                previousAssertionId, previousAssertionWasLease,
                sMacSystemSleepLeaseSeconds, "replaced system sleep")) {
        rememberPendingMacAssertion(
                previousAssertionId, sMacSystemSleepLeaseSeconds,
                "pending system sleep");
    }
    return true;
}

// After the hand disappears, replace active protection with a System Sleep
// Timer lease that powerd releases automatically, without a coverage gap.
static bool createMacSystemSleepLease(CFTimeInterval leaseSeconds) {
    IOPMAssertionID assertionId = kIOPMNullAssertionID;
    const IOReturn result = IOPMAssertionCreateWithDescription(
            kIOPMAssertPreventUserIdleSystemSleep,
            CFSTR("PICO emulator hand tracking inactive lease"),
            nullptr,
            nullptr,
            nullptr,
            leaseSeconds,
            kIOPMAssertionTimeoutActionRelease,
            &assertionId);
    if (result != kIOReturnSuccess) {
        dinfo("host-idle-inhibitor: failed to create system sleep lease ret=0x%x",
              result);
        // The state transition must not leave a non-expiring assertion behind.
        releaseMacSystemSleepAssertion();
        return false;
    }

    const IOPMAssertionID previousAssertionId = sSystemSleepAssertionId;
    const bool previousAssertionWasLease = sSystemSleepAssertionIsLease;
    sSystemSleepAssertionId = assertionId;
    sSystemSleepAssertionIsLease = true;
    if (previousAssertionId != kIOPMNullAssertionID &&
        !releaseMacAssertionOrArmTimeout(
                previousAssertionId, previousAssertionWasLease, leaseSeconds,
                "replaced system sleep")) {
        rememberPendingMacAssertion(previousAssertionId, leaseSeconds,
                                    "pending system sleep");
    }
    dinfo("host-idle-inhibitor: created system sleep lease duration=%llds id=%u",
          static_cast<long long>(leaseSeconds),
          sSystemSleepAssertionId);
    return true;
}

static void releaseMacDisplaySleepAssertion() {
    if (sDisplaySleepAssertionId == kIOPMNullAssertionID) {
        return;
    }
    const IOPMAssertionID assertionId = sDisplaySleepAssertionId;
    const bool wasLease = sDisplaySleepAssertionIsLease;
    if (!releaseMacAssertionOrArmTimeout(
                assertionId, wasLease,
                sMacDisplaySleepLeaseSeconds, "display sleep")) {
        rememberPendingMacAssertion(assertionId, sMacDisplaySleepLeaseSeconds,
                                    "pending display sleep");
    }
    // Keep the current slot available for the next state transition; pending
    // cleanup of this old ID is tracked independently.
    sDisplaySleepAssertionId = kIOPMNullAssertionID;
    sDisplaySleepAssertionIsLease = false;
}

static bool ensureMacDisplaySleepAssertion() {
    if (sDisplaySleepAssertionId != kIOPMNullAssertionID &&
        !sDisplaySleepAssertionIsLease) {
        return true;
    }
    IOPMAssertionID assertionId = kIOPMNullAssertionID;
    const IOReturn result = IOPMAssertionCreateWithName(
            kIOPMAssertPreventUserIdleDisplaySleep,
            kIOPMAssertionLevelOn,
            CFSTR("PICO emulator hand tracking active"),
            &assertionId);
    if (result == kIOReturnSuccess) {
        const IOPMAssertionID previousAssertionId = sDisplaySleepAssertionId;
        const bool previousAssertionWasLease =
                sDisplaySleepAssertionIsLease;
        sDisplaySleepAssertionId = assertionId;
        sDisplaySleepAssertionIsLease = false;
        if (previousAssertionId != kIOPMNullAssertionID &&
            !releaseMacAssertionOrArmTimeout(
                    previousAssertionId, previousAssertionWasLease,
                    sMacDisplaySleepLeaseSeconds,
                    "replaced display sleep")) {
            rememberPendingMacAssertion(
                    previousAssertionId, sMacDisplaySleepLeaseSeconds,
                    "pending display sleep");
        }
        return true;
    }
    dinfo("host-idle-inhibitor: failed to create display sleep assertion ret=0x%x",
          result);
    return false;
}

static bool createMacDisplaySleepLease(CFTimeInterval leaseSeconds) {
    IOPMAssertionID assertionId = kIOPMNullAssertionID;
    const IOReturn result = IOPMAssertionCreateWithDescription(
            kIOPMAssertPreventUserIdleDisplaySleep,
            CFSTR("PICO emulator hand tracking inactive lease"),
            nullptr,
            nullptr,
            nullptr,
            leaseSeconds,
            kIOPMAssertionTimeoutActionRelease,
            &assertionId);
    if (result != kIOReturnSuccess) {
        dinfo("host-idle-inhibitor: failed to create display sleep lease ret=0x%x",
              result);
        // The state transition must not leave a non-expiring assertion behind.
        releaseMacDisplaySleepAssertion();
        return false;
    }
    const IOPMAssertionID previousAssertionId = sDisplaySleepAssertionId;
    const bool previousAssertionWasLease = sDisplaySleepAssertionIsLease;
    sDisplaySleepAssertionId = assertionId;
    sDisplaySleepAssertionIsLease = true;
    if (previousAssertionId != kIOPMNullAssertionID &&
        !releaseMacAssertionOrArmTimeout(
                previousAssertionId, previousAssertionWasLease, leaseSeconds,
                "replaced display sleep")) {
        rememberPendingMacAssertion(previousAssertionId, leaseSeconds,
                                    "pending display sleep");
    }
    dinfo("host-idle-inhibitor: created display sleep lease duration=%llds id=%u",
          static_cast<long long>(leaseSeconds),
          sDisplaySleepAssertionId);
    return true;
}

static CFTimeInterval remainingMacLeaseSeconds(
        MacRetryClock::time_point deadline) {
    // steady_clock keeps retries independent from wall-clock adjustments.
    return std::chrono::duration<CFTimeInterval>(
                   deadline - MacRetryClock::now())
            .count();
}

static void retryPendingMacLeaseCreations() {
    if (sMacIdleInhibitionMode != MacIdleInhibitionMode::InactiveLease) {
        // A later Active or Released transition supersedes uncreated leases.
        sPendingDisplaySleepLease = false;
        sPendingSystemSleepLease = false;
        return;
    }

    if (sPendingSystemSleepLease) {
        const CFTimeInterval remainingSeconds =
                remainingMacLeaseSeconds(sSystemSleepLeaseDeadline);
        if (remainingSeconds <= 0 ||
            createMacSystemSleepLease(remainingSeconds)) {
            sPendingSystemSleepLease = false;
        }
    }
    if (sPendingDisplaySleepLease) {
        const CFTimeInterval remainingSeconds =
                remainingMacLeaseSeconds(sDisplaySleepLeaseDeadline);
        if (remainingSeconds <= 0 ||
            createMacDisplaySleepLease(remainingSeconds)) {
            sPendingDisplaySleepLease = false;
        }
    }
}

static void retryPendingMacWork(void*) {
    std::lock_guard<std::mutex> lock(sMacIdleInhibitionMutex);
    // Clear before retrying so failures can schedule exactly one next callback.
    sMacRetryScheduled = false;
    retryPendingMacAssertions();
    retryPendingMacLeaseCreations();
    scheduleMacRetryLocked();
}

static bool requestMacUserActivityPulseIfNeeded() {
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    ensureMacPowerSettingsLoaded();
    const qint64 activityIntervalMs = sMacUserActivityPulseIntervalMs;
    if (sLastMacUserActivityPulseMs > 0 &&
        nowMs >= sLastMacUserActivityPulseMs &&
        nowMs - sLastMacUserActivityPulseMs < activityIntervalMs) {
        return true;
    }
    IOReturn result = IOPMAssertionDeclareUserActivity(
            CFSTR("PICO emulator hand tracking active"),
            kIOPMUserActiveLocal,
            &sUserActivityAssertionId);
    if (result != kIOReturnSuccess &&
        sUserActivityAssertionId != kIOPMNullAssertionID) {
        sUserActivityAssertionId = kIOPMNullAssertionID;
        result = IOPMAssertionDeclareUserActivity(
                CFSTR("PICO emulator hand tracking active"),
                kIOPMUserActiveLocal,
                &sUserActivityAssertionId);
    }
    if (result != kIOReturnSuccess) {
        dinfo("host-idle-inhibitor: failed to declare user activity ret=0x%x",
              result);
        sUserActivityAssertionId = kIOPMNullAssertionID;
        sLastMacUserActivityPulseMs = 0;
        return false;
    }
    sLastMacUserActivityPulseMs = nowMs;
    return true;
}

static void updateMacHostIdleInhibition(bool active) {
    std::lock_guard<std::mutex> lock(sMacIdleInhibitionMutex);
    retryPendingMacAssertions();

    if (active) {
        sMacIdleInhibitionMode = MacIdleInhibitionMode::Active;
        sPendingDisplaySleepLease = false;
        sPendingSystemSleepLease = false;
        requestMacUserActivityPulseIfNeeded();
        ensureMacSystemSleepAssertion();
        ensureMacDisplaySleepAssertion();
    } else {
        ensureMacPowerSettingsLoaded();
        sMacIdleInhibitionMode = MacIdleInhibitionMode::InactiveLease;
        const auto now = MacRetryClock::now();
        // Both deadlines start at the same state edge, but retain their
        // independent system-configured durations.
        sSystemSleepLeaseDeadline =
                now + std::chrono::duration_cast<MacRetryClock::duration>(
                              std::chrono::duration<CFTimeInterval>(
                                      sMacSystemSleepLeaseSeconds));
        sDisplaySleepLeaseDeadline =
                now + std::chrono::duration_cast<MacRetryClock::duration>(
                              std::chrono::duration<CFTimeInterval>(
                                      sMacDisplaySleepLeaseSeconds));
        sPendingSystemSleepLease = true;
        sPendingDisplaySleepLease = true;
        retryPendingMacLeaseCreations();
        sLastMacUserActivityPulseMs = 0;
    }
    scheduleMacRetryLocked();
}
#endif

#ifdef _WIN32
static DWORD readWindowsDisplayIdleTimeoutSeconds(bool acPower) {
    GUID* activeScheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &activeScheme) != ERROR_SUCCESS ||
        !activeScheme) {
        return 0;
    }

    DWORD timeoutSeconds = 0;
    const DWORD result = acPower
            ? PowerReadACValueIndex(nullptr,
                                    activeScheme,
                                    &GUID_VIDEO_SUBGROUP,
                                    &GUID_VIDEO_POWERDOWN_TIMEOUT,
                                    &timeoutSeconds)
            : PowerReadDCValueIndex(nullptr,
                                    activeScheme,
                                    &GUID_VIDEO_SUBGROUP,
                                    &GUID_VIDEO_POWERDOWN_TIMEOUT,
                                    &timeoutSeconds);
    LocalFree(activeScheme);
    return result == ERROR_SUCCESS ? timeoutSeconds : 0;
}

static qint64 resolveWindowsHostUserActivityIntervalMs() {
    const DWORD acTimeoutSeconds = readWindowsDisplayIdleTimeoutSeconds(true);
    const DWORD dcTimeoutSeconds = readWindowsDisplayIdleTimeoutSeconds(false);
    DWORD timeoutSeconds = acTimeoutSeconds > 0 ? acTimeoutSeconds : dcTimeoutSeconds;
    if (acTimeoutSeconds > 0 && dcTimeoutSeconds > 0) {
        timeoutSeconds = std::min(acTimeoutSeconds, dcTimeoutSeconds);
    }
    if (timeoutSeconds == 0) {
        dinfo("host-idle-inhibitor: use default interval=%lldms, windows display timeout disabled or unavailable ac_display=%lus dc_display=%lus",
              static_cast<long long>(kDefaultHostUserActivityIntervalMs),
              static_cast<unsigned long>(acTimeoutSeconds),
              static_cast<unsigned long>(dcTimeoutSeconds));
        return kDefaultHostUserActivityIntervalMs;
    }
    const qint64 intervalMs =
            std::max(kHostUserActivityMinIntervalMs,
                     static_cast<qint64>(timeoutSeconds) * 1000 *
                             kHostUserActivityIntervalPercent / 100);
    dinfo("host-idle-inhibitor: windows display ac=%lus dc=%lus selected=%lus interval=%lldms",
          static_cast<unsigned long>(acTimeoutSeconds),
          static_cast<unsigned long>(dcTimeoutSeconds),
          static_cast<unsigned long>(timeoutSeconds),
          static_cast<long long>(intervalMs));
    return intervalMs;
}

static qint64 hostUserActivityIntervalMs() {
    if (!sPowerSettingsLoaded) {
        sPowerSettingsLoaded = true;
        sHostUserActivityIntervalMs = resolveWindowsHostUserActivityIntervalMs();
    }
    return sHostUserActivityIntervalMs;
}

static void requestHostWakePulseIfNeeded() {
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const qint64 activityIntervalMs = hostUserActivityIntervalMs();
    if (sLastHostWakePulseMs > 0 &&
        nowMs >= sLastHostWakePulseMs &&
        (nowMs - sLastHostWakePulseMs) < activityIntervalMs) {
        return;
    }

    sLastHostWakePulseMs = nowMs;
    if (SetThreadExecutionState(ES_DISPLAY_REQUIRED) == 0) {
        dinfo("host-idle-inhibitor: failed to declare display activity");
    }
}

#endif

void PICOSetHostUserActivityActive(bool active) {
#ifdef __APPLE__
    updateMacHostIdleInhibition(active);
#elif defined(_WIN32)
    if (active) {
        requestHostWakePulseIfNeeded();
    } else {
        sLastHostWakePulseMs = 0;
    }
#else
    (void)active;
#endif
}

void PICOReleaseHostIdleInhibition() {
#ifdef __APPLE__
    std::lock_guard<std::mutex> lock(sMacIdleInhibitionMutex);
    // Stop may not create new leases, but existing assertion-release failures
    // remain eligible for background retry.
    sMacIdleInhibitionMode = MacIdleInhibitionMode::Released;
    sPendingDisplaySleepLease = false;
    sPendingSystemSleepLease = false;
    retryPendingMacAssertions();
    releaseMacDisplaySleepAssertion();
    releaseMacSystemSleepAssertion();
    if (sUserActivityAssertionId != kIOPMNullAssertionID) {
        const IOPMAssertionID assertionId = sUserActivityAssertionId;
        if (!releaseMacAssertionOrArmTimeout(
                    assertionId, false, sMacDisplaySleepLeaseSeconds,
                    "user activity")) {
            rememberPendingMacAssertion(assertionId,
                                        sMacDisplaySleepLeaseSeconds,
                                        "pending user activity");
        }
        sUserActivityAssertionId = kIOPMNullAssertionID;
    }
    sLastMacUserActivityPulseMs = 0;
    scheduleMacRetryLocked();
#elif defined(_WIN32)
    sLastHostWakePulseMs = 0;
#endif
}
