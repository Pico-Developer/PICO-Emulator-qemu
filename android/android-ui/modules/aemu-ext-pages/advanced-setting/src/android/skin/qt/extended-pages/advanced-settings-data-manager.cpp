/*
 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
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

#include "advanced-settings-data-manager.h"

#include <algorithm>

#include <QSettings>

#include "android/avd/info.h"
#include "android/base/system/System.h"
#include "android/console.h"
#include "android/skin/qt/qt-settings.h"
#include "android/utils/debug.h"

namespace {

constexpr qint64 kBytesPerGiB = 1024LL * 1024LL * 1024LL;
constexpr int kMiBPerGiB = 1024;
constexpr int kMinStorageGiB = 6;
constexpr int kMinMemoryGiB = 6;
constexpr int kMaxMemoryGiB = 12;
constexpr int kMaxMemoryMiB = kMaxMemoryGiB * kMiBPerGiB;
constexpr const char* kGraphicsPresetKey = "advanced_setting/graphics_preset";

struct ResolutionConfig {
    int width;
    int height;
    const char* skinName;
};

ResolutionConfig resolutionConfigForIndex(int index) {
    switch (index) {
        case 0:
            return {1440, 1438, "1440x1438"};
        case 1:
            return {2160, 2158, "2160x2158"};
        case 2:
            return {2560, 2558, "2560x2558"};
        default:
            return {0, 0, nullptr};
    }
}

int configuredMemoryMiB() {
    const AndroidHwConfig* hw = getConsoleAgents()->settings->hw();
    int memoryMiB = hw ? hw->hw_ramSize : 0;
    if (memoryMiB <= 0) {
        AvdInfo* avd = getConsoleAgents()->settings->avdInfo();
        memoryMiB = avd ? avdInfo_getRamSize(avd) : 0;
    }
    return memoryMiB;
}

}  // namespace

AdvancedSettingsDataManager& AdvancedSettingsDataManager::instance() {
    static AdvancedSettingsDataManager manager;
    return manager;
}

AdvancedSettingsDataManager::AdvancedSettingsDataManager() = default;

void AdvancedSettingsDataManager::initialize() {
    if (mInitialized) {
        return;
    }

    initializeStorage();
    initializeMemory();
    // 根据两部分数据，计算当前应该显示哪个图形预设：
    reconcileGraphicsPreset();
    mAppliedGraphicsPreset = mPendingGraphicsPreset;
    mAppliedGraphics = mPendingGraphics;
    mInitialized = true;
    emit stateChanged();
}

const AdvancedSettingsDataManager::GraphicsSettings&
AdvancedSettingsDataManager::appliedGraphics() const {
    return mAppliedGraphics;
}

const AdvancedSettingsDataManager::GraphicsSettings&
AdvancedSettingsDataManager::pendingGraphics() const {
    return mPendingGraphics;
}

AdvancedSettingsDataManager::GraphicsPreset
AdvancedSettingsDataManager::appliedGraphicsPreset() const {
    return mAppliedGraphicsPreset;
}

AdvancedSettingsDataManager::GraphicsPreset
AdvancedSettingsDataManager::pendingGraphicsPreset() const {
    return mPendingGraphicsPreset;
}

int AdvancedSettingsDataManager::appliedStorageGiB() const {
    return mAppliedStorageGiB;
}

int AdvancedSettingsDataManager::pendingStorageGiB() const {
    return mPendingStorageGiB;
}

int AdvancedSettingsDataManager::minStorageGiB() const {
    return mMinStorageGiB;
}

int AdvancedSettingsDataManager::maxStorageGiB() const {
    return mMaxStorageGiB;
}

int AdvancedSettingsDataManager::appliedMemoryGiB() const {
    return mAppliedMemoryGiB;
}

int AdvancedSettingsDataManager::pendingMemoryGiB() const {
    return mPendingMemoryGiB;
}

int AdvancedSettingsDataManager::minMemoryGiB() const {
    return mMinMemoryGiB;
}

int AdvancedSettingsDataManager::maxMemoryGiB() const {
    return mMaxMemoryGiB;
}

bool AdvancedSettingsDataManager::hasPendingChanges() const {
    return mPendingGraphics != mAppliedGraphics ||
           mPendingGraphicsPreset != mAppliedGraphicsPreset ||
           mPendingStorageGiB != mAppliedStorageGiB ||
           mPendingMemoryGiB != mAppliedMemoryGiB;
}

bool AdvancedSettingsDataManager::storageModified() const {
    return mPendingStorageGiB != mAppliedStorageGiB;
}

bool AdvancedSettingsDataManager::shouldPassAvdNameOnRestartClose() const {
    return mShouldPassAvdNameOnRestartClose;
}

void AdvancedSettingsDataManager::setPendingGraphicsPreset(
        GraphicsPreset preset) {
    mPendingGraphicsPreset = preset;
    if (preset == GraphicsPreset::Custom) {
        if (mAppliedGraphicsPreset == GraphicsPreset::Custom) {
            mPendingGraphics = mAppliedGraphics;
        }
    } else {
        mPendingGraphics = graphicsForPreset(preset);
    }
    emit stateChanged();
}

void AdvancedSettingsDataManager::setPendingHighDef2D(int value) {
    if (value != 0 && value != 1) {
        return;
    }
    mPendingGraphics.highDef2D = value;
    mPendingGraphicsPreset = GraphicsPreset::Custom;
    emit stateChanged();
}

void AdvancedSettingsDataManager::setPendingResolution(int value) {
    if (value < 0 || value > 2) {
        return;
    }
    mPendingGraphics.resolution = value;
    mPendingGraphicsPreset = GraphicsPreset::Custom;
    emit stateChanged();
}

void AdvancedSettingsDataManager::setPendingMsaa(int value) {
    if (value != 0 && value != 2 && value != 4) {
        return;
    }
    mPendingGraphics.msaa = value;
    mPendingGraphicsPreset = GraphicsPreset::Custom;
    emit stateChanged();
}

void AdvancedSettingsDataManager::setPendingStorageGiB(int value) {
    const int clampedValue =
            std::min(std::max(value, mMinStorageGiB), mMaxStorageGiB);
    if (mPendingStorageGiB == clampedValue) {
        return;
    }
    mPendingStorageGiB = clampedValue;
    emit stateChanged();
}

void AdvancedSettingsDataManager::setPendingMemoryGiB(int value) {
    const int clampedValue =
            std::min(std::max(value, mMinMemoryGiB), mMaxMemoryGiB);
    if (mPendingMemoryGiB == clampedValue) {
        return;
    }
    mPendingMemoryGiB = clampedValue;
    emit stateChanged();
}

void AdvancedSettingsDataManager::updateRomGraphicsProperty(SystemPropType type,
                                                            int value) {
    switch (type) {
        case SystemPropType::GRAPHIC_2D_HD:
            if (value != 0 && value != 1) {
                return;
            }
            mAppliedGraphics.highDef2D = value;
            mPendingGraphics.highDef2D = value;
            mHasRomHighDef2D = true;
            break;
        case SystemPropType::MSAA_LEVEL:
            if (value == 1) {
                value = 0;
            }
            if (value != 0 && value != 2 && value != 4) {
                return;
            }
            mAppliedGraphics.msaa = value;
            mPendingGraphics.msaa = value;
            mHasRomMsaa = true;
            break;
        case SystemPropType::RESOLUTION_LEVEL:
            if (value < 0 || value > 2) {
                return;
            }
            mAppliedGraphics.resolution = value;
            mPendingGraphics.resolution = value;
            mHasRomResolution = true;
            break;
        default:
            return;
    }

    if (mHasRomHighDef2D && mHasRomResolution && mHasRomMsaa) {
        reconcileGraphicsPreset();
        mAppliedGraphicsPreset = mPendingGraphicsPreset;
        mAppliedGraphics = mPendingGraphics;
    }
    emit stateChanged();
}

void AdvancedSettingsDataManager::restorePendingChanges() {
    if (!hasPendingChanges()) {
        return;
    }

    mPendingGraphics = mAppliedGraphics;
    mPendingGraphicsPreset = mAppliedGraphicsPreset;
    mPendingStorageGiB = mAppliedStorageGiB;
    mPendingMemoryGiB = mAppliedMemoryGiB;
    emit stateChanged();
}

bool AdvancedSettingsDataManager::applyPendingGraphicsChanges() {
    const bool graphicsModified = mPendingGraphics != mAppliedGraphics;
    const bool presetModified =
            mPendingGraphicsPreset != mAppliedGraphicsPreset;
    dinfo("%s: changes: graphics=%d, preset=%d; "
          "highDef2D=%d->%d, resolution=%d->%d, msaa=%d->%d, preset=%d->%d",
          __func__, graphicsModified, presetModified,
          mAppliedGraphics.highDef2D, mPendingGraphics.highDef2D,
          mAppliedGraphics.resolution, mPendingGraphics.resolution,
          mAppliedGraphics.msaa, mPendingGraphics.msaa,
          static_cast<int>(mAppliedGraphicsPreset),
          static_cast<int>(mPendingGraphicsPreset));
    if (!graphicsModified && !presetModified) {
        dinfo("%s: no changes to apply; restartRequired=0", __func__);
        return false;
    }

    if (graphicsModified) {
        dinfo("%s: applying graphics settings: send highDef2D=%d, "
              "resolution=%d, msaa=%d to guest and update resolution config",
              __func__, mPendingGraphics.highDef2D, mPendingGraphics.resolution,
              mPendingGraphics.msaa);
        sendGraphicsCommand(HostCommandType::SET_GRAPHIC_2D_HD,
                            mPendingGraphics.highDef2D);
        sendGraphicsCommand(HostCommandType::SET_RESOLUTION_LEVEL,
                            mPendingGraphics.resolution);
        sendGraphicsCommand(HostCommandType::SET_MSAA_LEVEL,
                            mPendingGraphics.msaa);
        applyResolutionSettings();
    }

    dinfo("%s: saving graphics preset=%d to AVD config", __func__,
          static_cast<int>(mPendingGraphicsPreset));
    saveGraphicsPresetToAvdConf(mPendingGraphicsPreset);
    mAppliedGraphics = mPendingGraphics;
    mAppliedGraphicsPreset = mPendingGraphicsPreset;
    emit stateChanged();
    const bool restartRequired = graphicsModified;
    dinfo("%s: apply completed; restartRequired=%d (%s)", __func__,
          restartRequired,
          restartRequired ? "graphics settings changed"
                          : "only graphics preset changed");
    return restartRequired;
}

void AdvancedSettingsDataManager::applyPendingChanges() {
    if (!hasPendingChanges()) {
        return;
    }

    const bool storageWasModified = storageModified();
    applyPendingGraphicsChanges();
    if (storageWasModified) {
        saveStorageSpaceToConfigIni();
        mShouldPassAvdNameOnRestartClose = true;
    }
    if (mPendingMemoryGiB != mAppliedMemoryGiB) {
        saveMemorySpaceToConfigIni();
    }

    mAppliedStorageGiB = mPendingStorageGiB;
    mAppliedMemoryGiB = mPendingMemoryGiB;
    emit stateChanged();
}

AdvancedSettingsDataManager::GraphicsPreset
AdvancedSettingsDataManager::presetForGraphics(
        const GraphicsSettings& settings) const {
    if (settings == GraphicsSettings{0, 0, 0}) {
        return GraphicsPreset::SmoothLow;
    }
    if (settings == GraphicsSettings{0, 1, 2}) {
        return GraphicsPreset::BalancedMedium;
    }
    if (settings == GraphicsSettings{1, 2, 4}) {
        return GraphicsPreset::HighDefinitionHigh;
    }
    return GraphicsPreset::Custom;
}

AdvancedSettingsDataManager::GraphicsSettings
AdvancedSettingsDataManager::graphicsForPreset(GraphicsPreset preset) const {
    switch (preset) {
        case GraphicsPreset::SmoothLow:
            return {0, 0, 0};
        case GraphicsPreset::BalancedMedium:
            return {0, 1, 2};
        case GraphicsPreset::HighDefinitionHigh:
            return {1, 2, 4};
        case GraphicsPreset::Custom:
        default:
            return mPendingGraphics;
    }
}

QString AdvancedSettingsDataManager::avdSettingsFilePath() const {
    const AvdInfo* avd = getConsoleAgents()->settings->avdInfo();
    if (!avd) {
        return QString();
    }

    const char* avdPath = avdInfo_getContentPath(avd);
    if (!avdPath) {
        return QString();
    }

    return QString::fromUtf8(avdPath) +
           QString(Ui::Settings::PER_AVD_SETTINGS_NAME);
}

int AdvancedSettingsDataManager::loadSavedGraphicsPresetIndex() const {
    const QString avdSettingsFile = avdSettingsFilePath();
    if (avdSettingsFile.isEmpty()) {
        return -1;
    }

    const QSettings avdSettings(avdSettingsFile, QSettings::IniFormat);
    const QVariant savedValue =
            avdSettings.value(QLatin1String(kGraphicsPresetKey));
    if (!savedValue.isValid()) {
        return -1;
    }

    const int presetIndex = savedValue.toInt();
    return presetIndex >= static_cast<int>(GraphicsPreset::SmoothLow) &&
                           presetIndex <=
                                   static_cast<int>(GraphicsPreset::Custom)
                   ? presetIndex
                   : -1;
}

void AdvancedSettingsDataManager::saveGraphicsPresetToAvdConf(
        GraphicsPreset preset) const {
    const QString avdSettingsFile = avdSettingsFilePath();
    if (avdSettingsFile.isEmpty()) {
        return;
    }

    QSettings avdSettings(avdSettingsFile, QSettings::IniFormat);
    avdSettings.setValue(QLatin1String(kGraphicsPresetKey),
                         static_cast<int>(preset));
    avdSettings.sync();
}

void AdvancedSettingsDataManager::reconcileGraphicsPreset() {
    const GraphicsPreset matchedPreset = presetForGraphics(mPendingGraphics);
    const int savedPresetIndex = loadSavedGraphicsPresetIndex();
    GraphicsPreset preset = matchedPreset;

    if (savedPresetIndex == static_cast<int>(GraphicsPreset::Custom)) {
        preset = GraphicsPreset::Custom;
    } else if (savedPresetIndex >=
                       static_cast<int>(GraphicsPreset::SmoothLow) &&
               savedPresetIndex <=
                       static_cast<int>(GraphicsPreset::HighDefinitionHigh)) {
        const auto savedPreset = static_cast<GraphicsPreset>(savedPresetIndex);
        preset = savedPreset == matchedPreset ? savedPreset
                                              : GraphicsPreset::Custom;
    }

    mPendingGraphicsPreset = preset;
}

void AdvancedSettingsDataManager::initializeStorage() {
    qint64 availableBytes = 0;
    AvdInfo* avd = getConsoleAgents()->settings->avdInfo();
    if (!avd) {
        derror("%s: failed to get AvdInfo; storage settings will use the "
               "minimum fallback value",
               __func__);
    } else if (const char* contentPath = avdInfo_getContentPath(avd)) {
        android::base::System::FileSize freeBytes = 0;
        if (android::base::System::get()->pathFreeSpace(contentPath,
                                                        &freeBytes)) {
            availableBytes = static_cast<qint64>(freeBytes);
            dinfo("%s: contentPath=%s, availableBytes=%lld, "
                  "availableGiB=%lld",
                  __func__, contentPath,
                  static_cast<long long>(availableBytes),
                  static_cast<long long>(availableBytes / kBytesPerGiB));
        } else {
            derror("%s: failed to query free space for contentPath=%s; "
                   "maximum storage will fall back to %d GiB",
                   __func__, contentPath, kMinStorageGiB);
        }
    } else {
        derror("%s: AVD content path is unavailable; maximum storage will "
               "fall back to %d GiB",
               __func__, kMinStorageGiB);
    }

    const qint64 recommendedGiB = ((availableBytes * 8) / 10) / kBytesPerGiB;
    mMinStorageGiB = kMinStorageGiB;
    mMaxStorageGiB = recommendedGiB < mMinStorageGiB
                             ? mMinStorageGiB
                             : static_cast<int>(recommendedGiB);

    int storageGiB = mMinStorageGiB;
    if (avd) {
        const qint64 sizeBytes = avdInfo_getDataPartitionSize(avd);
        if (sizeBytes > 0) {
            storageGiB = static_cast<int>((sizeBytes + kBytesPerGiB - 1) /
                                          kBytesPerGiB);
            dinfo("%s: configuredDataPartitionBytes=%lld, "
                  "configuredStorageGiB=%d",
                  __func__, static_cast<long long>(sizeBytes), storageGiB);
        } else {
            dwarning("%s: invalid data partition size=%lld; using fallback "
                     "storage=%d GiB",
                     __func__, static_cast<long long>(sizeBytes),
                     mMinStorageGiB);
        }
    }
    mAppliedStorageGiB =
            std::min(std::max(storageGiB, mMinStorageGiB), mMaxStorageGiB);
    mPendingStorageGiB = mAppliedStorageGiB;
    dinfo("%s: recommendedStorageGiB=%lld, range=[%d, %d] GiB, "
          "appliedStorageGiB=%d, pendingStorageGiB=%d",
          __func__, static_cast<long long>(recommendedGiB), mMinStorageGiB,
          mMaxStorageGiB, mAppliedStorageGiB, mPendingStorageGiB);
}

void AdvancedSettingsDataManager::initializeMemory() {
    const int configuredMiB = configuredMemoryMiB();
    const auto usage = android::base::System::get()->getMemUsage();
    int maxMemoryMiB = std::min(static_cast<int>(usage.total_phys_memory /
                                                 (1024ULL * 1024ULL) * 5 / 8),
                                kMaxMemoryMiB);
    if (maxMemoryMiB <= 0) {
        maxMemoryMiB = std::min(configuredMiB, kMaxMemoryMiB);
    }
    maxMemoryMiB = std::max(maxMemoryMiB, kMinMemoryGiB * kMiBPerGiB);

    mMinMemoryGiB = kMinMemoryGiB;
    mMaxMemoryGiB = maxMemoryMiB / kMiBPerGiB;
    const int configuredGiB =
            configuredMiB > 0 ? (configuredMiB + kMiBPerGiB - 1) / kMiBPerGiB
                              : mMinMemoryGiB;
    mAppliedMemoryGiB =
            std::min(std::max(configuredGiB, mMinMemoryGiB), mMaxMemoryGiB);
    mPendingMemoryGiB = mAppliedMemoryGiB;
}

void AdvancedSettingsDataManager::saveStorageSpaceToConfigIni() {
    AvdInfo* avd = getConsoleAgents()->settings->avdInfo();
    if (!avd) {
        return;
    }

    const int64_t storageBytes =
            static_cast<int64_t>(mPendingStorageGiB) * kBytesPerGiB;
    avdInfo_replaceDataPartitionSizeInConfigIni(avd, storageBytes);
}

void AdvancedSettingsDataManager::saveMemorySpaceToConfigIni() {
    AvdInfo* avd = getConsoleAgents()->settings->avdInfo();
    if (!avd) {
        return;
    }

    const int memoryMiB = mPendingMemoryGiB * kMiBPerGiB;
    avdInfo_replaceRamSizeInConfigIni(avd, memoryMiB);
    if (AndroidHwConfig* hw = getConsoleAgents()->settings->hw()) {
        hw->hw_ramSize = memoryMiB;
    }
}

void AdvancedSettingsDataManager::applyResolutionSettings() {
    const ResolutionConfig config =
            resolutionConfigForIndex(mPendingGraphics.resolution);
    if (config.width <= 0 || config.height <= 0 || !config.skinName) {
        return;
    }

    AvdInfo* avd = getConsoleAgents()->settings->avdInfo();
    if (avd) {
        avdInfo_replaceResolutionInConfigIni(avd, config.width, config.height,
                                             config.skinName);
    }
}

void AdvancedSettingsDataManager::sendGraphicsCommand(HostCommandType type,
                                                      int value) {
    const HostCommand hostCmd{type, value};
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}
