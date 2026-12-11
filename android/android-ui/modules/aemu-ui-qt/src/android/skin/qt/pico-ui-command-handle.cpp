/*
 * Copyright (c) 2024 ByteDance Ltd.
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
#include "android/skin/qt/pico-ui-command-handle.h"

#include "android/avd/info.h"
#include "android/avd/util.h"
#include "aemu/base/async/ThreadLooper.h"
#include "android/base/files/IniFile.h"
#include "android/cmdline-option.h"
#include "android/console.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/extended-pages/advanced-settings-data-manager.h"
#include "android/skin/qt/scene-data-manager.h"
#include "android/skin/qt/extended-pages/recording-manager.h"
#include "android/skin/qt/pico-controller-simulator.h"
#include "android/skin/qt/pico-eyehand-simulator.h"
#include "android/skin/qt/pico-hmd-simulator.h"
#include "android/skin/qt/screenshot-manager.h"
#include "android/skin/qt/tool-window.h"
#include "android/skin/winsys.h"
#include "aemu/base/trackingEvent.h"
#include "android/snapshot/Quickboot.h"
#include "host-common/feature_control.h"
#include "host-common/snapshot_interface.h"
#if ENABLE_HANDTRACKING
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#endif

#include <QMap>
#include <QStringList>

#ifndef DEBUG
#define DEBUG 1
#endif

#if DEBUG
#include "android/utils/debug.h"
#define D(...) VERBOSE_PRINT(surface, __VA_ARGS__)
#else
#define D(...) ((void)0)
#endif

#include <QDir>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QString>
#include <QSettings>
#include <QUrl>

#include <cstring>
#include <optional>

#ifdef _WIN32
#include "aemu/base/sockets/Winsock.h"
#else
#include <arpa/inet.h>
#endif

static const int DEFAULT_HORIZONTAL_FOV = 80;
static constexpr char kConfigIniFileName[] = "config.ini";
static constexpr char kHardwareQemuIniFileName[] = "hardware-qemu.ini";
static constexpr char kFastbootForceColdBootKey[] = "fastboot.forceColdBoot";
static constexpr char kIniValueYes[] = "yes";
static constexpr char kIniValueNo[] = "no";
static constexpr char kSnapshotsDirName[] = "snapshots";

using Ui::Settings::SaveSnapshotOnExit;
using Ui::Settings::SnapshotType;
using android::base::IniFile;

static std::string toStdString(const QString& value) {
    return value.toStdString();
}

static bool writeFastbootForceColdBootSetting(const QString& iniPath,
                                              bool forceColdBoot) {
    if (iniPath.isEmpty()) {
        return false;
    }

    dinfo("writeFastbootForceColdBootSetting %s: %s == %d", toStdString(iniPath).c_str(),
           kFastbootForceColdBootKey, forceColdBoot);
    IniFile iniFile(toStdString(iniPath));
    iniFile.read();
    iniFile.setString(kFastbootForceColdBootKey,
                      forceColdBoot ? kIniValueYes : kIniValueNo);
    return iniFile.write();
}

static void applyRuntimeSnapshotSelection(SnapshotType snapshotType) {
    const bool forceColdBoot = snapshotType == SnapshotType::None;
    auto* settings = getConsoleAgents()->settings;

    settings->hw()->fastboot_forceColdBoot = forceColdBoot;
    settings->android_cmdLineOptions()->no_snapshot_save = forceColdBoot;
    if (forceColdBoot) {
        settings->avdParams()->flags |= AVDINFO_NO_SNAPSHOT_SAVE_ON_EXIT;
        feature_set_enabled_override(kFeature_VulkanSnapshots, false);
    } else {
        settings->avdParams()->flags &= ~AVDINFO_NO_SNAPSHOT_SAVE_ON_EXIT;
        feature_set_enabled_override(kFeature_VulkanSnapshots, true);
    }

    getConsoleAgents()->emu->setUserSettingIsDontSaveSnapshot(forceColdBoot);
}

namespace {

constexpr int64_t kBytesPerGiB = 1024LL * 1024LL * 1024LL;

struct CaptureCommandOptions {
    QString filePath;
    std::optional<bool> force16By9;
    std::optional<bool> captureCursor;
};

bool parseCaptureCommandOptions(const std::string& extra,
                                bool allowCaptureCursor,
                                CaptureCommandOptions* options,
                                QString* error) {
    *options = {};
    if (extra.empty()) {
        return true;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
            QByteArray::fromStdString(extra), &parseError);
    if (parseError.error != QJsonParseError::NoError ||
        !document.isObject()) {
        options->filePath = QString::fromStdString(extra);
        return true;
    }

    const QJsonObject object = document.object();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const bool supported =
                it.key() == "filePath" || it.key() == "force16By9" ||
                (allowCaptureCursor && it.key() == "captureCursor");
        if (!supported) {
            if (error) {
                *error = QString("capture options contain unsupported field: %1")
                                 .arg(it.key());
            }
            return false;
        }
    }
    if (object.contains("filePath")) {
        if (!object.value("filePath").isString()) {
            if (error) {
                *error = "capture option filePath must be a string";
            }
            return false;
        }
        options->filePath = object.value("filePath").toString();
    }
    if (object.contains("force16By9")) {
        if (!object.value("force16By9").isBool()) {
            if (error) {
                *error = "capture option force16By9 must be a boolean";
            }
            return false;
        }
        options->force16By9 = object.value("force16By9").toBool();
    }
    if (object.contains("captureCursor")) {
        if (!object.value("captureCursor").isBool()) {
            if (error) {
                *error = "capture option captureCursor must be a boolean";
            }
            return false;
        }
        options->captureCursor = object.value("captureCursor").toBool();
    }
    return true;
}

void sendTrackingEvent(int eventType, const QMap<QString, QString>& keyValues) {
    QStringList msgLines;

    for (auto it = keyValues.cbegin(); it != keyValues.cend(); ++it) {
        msgLines.append(
                QStringLiteral("        \"%1\": \"%2\"").arg(it.key(),
                                                             it.value()));
    }
    QString msg = QStringLiteral("{\n%1\n        }").arg(msgLines.join(",\n"));
    android::base::tracking_event_send(eventType, msg.toStdString());
}

QString resolutionTrackingValue(int32_t value) {
    switch (value) {
        case 0:
            return QStringLiteral("1440x1438");
        case 1:
            return QStringLiteral("2160x2158");
        case 2:
            return QStringLiteral("2560x2558");
        default:
            return QStringLiteral("");
    }
}

void appendGraphicSettingTrackingEvent(QMap<QString, QString>* keyValues,
                                      SystemPropType type,
                                      int32_t value) {
    if (!keyValues) {
        return;
    }

    QString keyText;
    QString valueText;
    switch (type) {
        case SystemPropType::GRAPHIC_2D_HD:
            keyText = QStringLiteral("rom_2d_hg");
            valueText = QString::number(value);
            break;
        case SystemPropType::MSAA_LEVEL:
            keyText = QStringLiteral("rom_msaa");
            valueText = QString::number(value);
            break;
        case SystemPropType::RESOLUTION_LEVEL:
            keyText = QStringLiteral("rom_pixel");
            valueText = resolutionTrackingValue(value);
            break;
        default:
            return;
    }

    keyValues->insert(keyText, valueText);
}

void appendStartupVmConfigTrackingEvent(QMap<QString, QString>* keyValues) {
    if (!keyValues) {
        return;
    }

    if (const AvdInfo* avd = getConsoleAgents()->settings->avdInfo()) {
        const int64_t dataPartitionSizeBytes = avdInfo_getDataPartitionSize(avd);
        if (dataPartitionSizeBytes > 0) {
            const int64_t dataPartitionSizeGiB =
                    (dataPartitionSizeBytes + kBytesPerGiB - 1) / kBytesPerGiB;
            keyValues->insert(QStringLiteral("rom_disk_size"), QString::number(dataPartitionSizeGiB));
        }
    }

    if (const auto* hw = getConsoleAgents()->settings->hw()) {
        if (hw->hw_cpu_ncore > 0) {
            keyValues->insert(QStringLiteral("rom_cpu_core"), QString::number(hw->hw_cpu_ncore));
        }
        if (hw->hw_ramSize > 0) {
            keyValues->insert(QStringLiteral("rom_memory"), QString::number(hw->hw_ramSize));
        }
    }
}

#if ENABLE_HANDTRACKING
void reportStartupHandTrackingTrackingEvent() {
    static bool sHasReportedStartupHandTracking = false;
    if (sHasReportedStartupHandTracking) {
        return;
    }

    const QString handTrackingEnabled =
            HandRuntimeConfig::isGuestHandtrackingEnabled()
                    ? QStringLiteral("1")
                    : QStringLiteral("0");
    sendTrackingEvent(3, {{QStringLiteral("hand_tracking"),
                           handTrackingEnabled}});
    sHasReportedStartupHandTracking = true;
}
#endif

}  // namespace

static void handleGuestToHostCommand(void* handle,
                                     const uint8_t* buf,
                                     size_t size) {
    auto cmdHandle = static_cast<PicoUiCommandHandle*>(handle);
    GuestCommand guestCommand;
    memcpy(&guestCommand, buf, sizeof(guestCommand));
    guestCommand.type = ntohl(guestCommand.type);
    dinfo("%s: guestCommand.type: %d", __func__, guestCommand.type);
    emit cmdHandle->handleGuestCommand(guestCommand);
}

PicoUiCommandHandle::PicoUiCommandHandle(EmulatorQtWindow* emulatorWindow,
                                         QObject* parent)
    : QObject(parent), mEmulatorWindow(emulatorWindow) {
    qRegisterMetaType<GuestCommand>();
    QObject::connect(this, &PicoUiCommandHandle::handleGuestCommand, this,
                     &PicoUiCommandHandle::slot_handleGuestCommand);

    getConsoleAgents()->picopipe->setEnabled(true);
    getConsoleAgents()->picopipe->registerGuestPicoemuCallback(
            "emuqtcommand", &handleGuestToHostCommand, this);

    mHMDSimulator = new PicoHMDSimulator(mEmulatorWindow, this, this);
    mControllerSimulator =
            new PicoControllerSimulator(mEmulatorWindow, this, this);
    mEyeHandSimulator = new PicoEyeHandSimulator(mEmulatorWindow, this, this);
    SceneDataManager::instance().setCameraResetCallback(
            [this]() { resetCameraPose(); });
    SceneDataManager::instance().setAdbInterface(
            mEmulatorWindow ? mEmulatorWindow->getAdbInterface() : nullptr);
    char* avdPath = path_getAvdContentPath(
            getConsoleAgents()->settings->hw()->avd_name);
    if (avdPath) {
        SceneDataManager::instance().setCustomSceneStorageDirectory(
                QString::fromUtf8(avdPath));
        free(avdPath);
    }

    startedFromIDE = getConsoleAgents()
                             ->settings->android_cmdLineOptions()
                             ->qt_hide_window;

    mDisplayMode = DisplayMode::LEFT_EYE;

    // Initialize viewport size for hand tracking from hardware settings
    int w = getConsoleAgents()->settings->hw()->hw_lcd_width;
    int h = getConsoleAgents()->settings->hw()->hw_lcd_height;
#if ENABLE_HANDTRACKING
    HandRuntimeConfig::setViewportSize(w, h);
#endif
}

PicoUiCommandHandle::~PicoUiCommandHandle() {
    getConsoleAgents()->picopipe->setEnabled(false);
    if (mControllerSimulator) {
        delete mControllerSimulator;
        mControllerSimulator = nullptr;
    }
    if (mEyeHandSimulator) {
        delete mEyeHandSimulator;
        mEyeHandSimulator = nullptr;
    }
    if (mHMDSimulator) {
        delete mHMDSimulator;
        mHMDSimulator = nullptr;
    }
    SceneDataManager::instance().setCameraResetCallback(nullptr);
    SceneDataManager::instance().setAdbInterface(nullptr);
}

bool PicoUiCommandHandle::handleTestServerCommand(const QString& command,
                                                 const QJsonValue& extra,
                                                 QJsonObject& data, QString* error) {
    // 对外命令的名称和枚举在此统一维护。
    static const QMap<QString, QtUICommand> kCommands = {
            {"TOOL_SCREENSHOT", QtUICommand::TOOL_SCREENSHOT},
            {"TOOL_RECORD_SCREEN", QtUICommand::TOOL_RECORD_SCREEN},
            {"TOOL_STOP_RECORD", QtUICommand::TOOL_STOP_RECORD},
            {"TOOL_GET_RECORDING_STATE", QtUICommand::TOOL_GET_RECORDING_STATE},
            {"TOOL_HOME", QtUICommand::TOOL_HOME},
            {"TOOL_CONTROLLER", QtUICommand::TOOL_CONTROLLER},
            {"TOOL_KEYBOARD", QtUICommand::TOOL_KEYBOARD},
    };
    const auto commandIt = kCommands.constFind(command);
    if (commandIt == kCommands.cend()) {
        data = {};
        if (error) {
            *error = "unsupported UI command";
        }
        return false;
    }
    std::string forwardedExtra;
    if (extra.isString()) {
        forwardedExtra = extra.toString().toStdString();
    } else if (extra.isUndefined()) {
        forwardedExtra.clear();
    } else if ((command == "TOOL_SCREENSHOT" ||
                command == "TOOL_RECORD_SCREEN") &&
               extra.isObject()) {
        forwardedExtra =
                QJsonDocument(extra.toObject()).toJson(QJsonDocument::Compact)
                        .toStdString();
    } else {
        data = {};
        if (error) {
            *error = QString("%1 extra must be a string%2")
                             .arg(command,
                                  command == "TOOL_SCREENSHOT" ||
                                                  command == "TOOL_RECORD_SCREEN"
                                          ? " or capture options object"
                                          : "");
        }
        return false;
    }
    return handleUICommand(commandIt.value(), std::move(forwardedExtra), &data,
                           error);
}

bool PicoUiCommandHandle::handleUICommand(QtUICommand cmd,
                                         std::string extra,
                                         QJsonObject* data, QString* error) {
    QJsonObject ignoredResult;
    QJsonObject& result = data ? *data : ignoredResult;
    result = {};
    dinfo("%s: cmd=%d, extra=%s", __func__, cmd, extra.c_str());
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
    switch (cmd) {
        case QtUICommand::TOOL_HOME: {
            if (data && extra != "On" && extra != "Off") {
                return fail("TOOL_HOME extra must be On or Off");
            }
            bool down = extra == "On";
            backToHomePage(down);
            result = {{"accepted", true}, {"cmd", "TOOL_HOME"}};
            break;
        }
        case QtUICommand::TOOL_CONTROLLER: {
            if (data && extra != "On" && extra != "Off") {
                return fail("TOOL_CONTROLLER extra must be On or Off");
            }
            mControllerKeyOpen = extra == "On";

            // if current mode is controller tracking, we need to reset
            // to trigger the connection of controllers
            // if controller key is open, we need connect two controllers
            // if controller key is close, we need connect one controller
            if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
                setTrackingMode(TrackingMode::CONTROLLER_TRACKING);
            }

            if (mControllerKeyOpen) {
                mEmulatorWindow->picoExtendedWindow()->showPane(
                        PANE_IDX_CONTROLLER_SETTING);
            } else {
                mControllerSimulator->resetControllerPose();
            }
            result = {{"accepted", true}, {"cmd", "TOOL_CONTROLLER"}};
            break;
        }
        case QtUICommand::TOOL_KEYBOARD: {
            // Test Server 传入 data，沿用它原有的 On/Off 参数限制。
            if (data && extra != "On" && extra != "Off") {
                return fail("TOOL_KEYBOARD extra must be On or Off");
            }
            if (extra.empty()) {
                requestInputLanguageSwitch();
            } else {
                keyboardInputOpen = extra == "On";
            }
            result = {{"accepted", true}, {"cmd", "TOOL_KEYBOARD"}};
            break;
        }
        case QtUICommand::TOOL_DEBUGUI: {
            mEmulatorWindow->picoExtendedWindow()->showPane(
                        PANE_IDX_SETTINGS);
            break;
        }
        case QtUICommand::TOOL_SCREENSHOT: {
            CaptureCommandOptions options;
            if (!parseCaptureCommandOptions(extra, false, &options, error)) {
                return false;
            }
            QString path;
            if (data) {
                // 命令截图不闪白，也不显示截图预览浮窗。
                ScreenshotManager::Result captureResult;
                if (!ScreenshotManager::instance().capture(
                            ScreenshotManager::Source::Command,
                            options.filePath, options.force16By9,
                            &captureResult, error)) {
                    return false;
                }
                path = captureResult.filePath;
            } else {
                // UI 截图显示截图预览浮窗。
                if (!mEmulatorWindow->screenshot(
                            options.filePath, &path, error,
                            options.force16By9)) {
                    return false;
                }
            }
            result = {{"accepted", true}, {"cmd", "TOOL_SCREENSHOT"},
                      {"saved", true}, {"filePath", path}, {"format", "png"}};
            return true;
        }
        case QtUICommand::TOOL_RECORD_SCREEN:
        case QtUICommand::TOOL_STOP_RECORD: {
            const bool start = cmd == QtUICommand::TOOL_RECORD_SCREEN;
            const QString command = start ? "TOOL_RECORD_SCREEN" : "TOOL_STOP_RECORD";
            auto& manager = RecordingManager::instance();
            QString path = manager.filePath();
            CaptureCommandOptions options;
            if (start) {
                if (!parseCaptureCommandOptions(extra, true, &options, error)) {
                    result = {{"accepted", false}, {"cmd", command},
                              {"recording", true}, {"filePath", ""},
                              {"format", "mp4"}};
                    return false;
                }
                path = options.filePath;
                if (path.isEmpty()) {
                    path = RecordingManager::temporaryFilePath();
                }
            }
            result = {{"accepted", false}, {"cmd", command}, {"recording", start},
                      {"filePath", path}, {"format", "mp4"}};
            if (!start && manager.state() == RecordingManager::State::Idle) {
                const auto previousResult = manager.lastCommandResult();
                if (!previousResult.sessionId) {
                    return fail("No command recording session");
                }
                result.insert("filePath", previousResult.filePath);
                if (!previousResult.success) {
                    return fail(previousResult.error);
                }
                result.insert("accepted", true);
                return true;
            }
            bool accepted;
            if (start) {
                accepted = manager.startRecording(RecordingManager::Source::Command,
                                                  options.filePath, error,
                                                  options.force16By9,
                                                  options.captureCursor);
            } else {
                accepted = manager.stopRecording(error);
            }
            if (!accepted) {
                return false;
            }
            result.insert("accepted", true);
            result.insert("filePath", manager.filePath());
            return true;
        }
        case QtUICommand::TOOL_GET_RECORDING_STATE: {
            const auto& manager = RecordingManager::instance();
            const auto state = manager.state();
            const bool active = state != RecordingManager::State::Idle;
            const QString path = active ? manager.filePath() : manager.lastRecordingFilePath();
            QString source;
            if (active) {
                source = RecordingManager::sourceToString(manager.source());
            }
            result = {{"accepted", true}, {"cmd", "TOOL_GET_RECORDING_STATE"},
                      {"state", RecordingManager::stateToString(state)},
                      {"recording", active}, {"filePath", path},
                      {"source", source}, {"format", "mp4"}};
            return true;
        }
        case QtUICommand::TOOL_SETTINGS: {
            auto* const extendedWindow = mEmulatorWindow->picoExtendedWindow();
            if (extendedWindow->isVisible()) {
                extendedWindow->raise();
                extendedWindow->activateWindow();
            } else {
                extendedWindow->showPane(PANE_IDX_BATTERY);
            }
            break;
        }
        case QtUICommand::TOOL_HELP: {
            break;
        }
        case QtUICommand::PICO_SET_SNAPSHOT_TYPE: {
            applySnapshotSelection(
                    static_cast<SnapshotType>(std::stoi(extra)));
            break;
        }
        case QtUICommand::OPA_INTERACTION: {
            if(extra == "LEFT" || extra == "RIGHT") {
                bool isLeft = extra == "LEFT";
                dinfo("%s: invoke set tracking mode to %s", __func__,
                        isLeft ? "LEFT_CONTROLLER_TRACKING" : "RIGHT_CONTROLLER_TRACKING");

                OperationMode mode = isLeft ? OperationMode::LEFT_CONTROLLER :
                                              OperationMode::RIGHT_CONTROLLER;
                mOnlineHand = isLeft ? EmuHand::LEFT_HAND : EmuHand::RIGHT_HAND;
                mHMDSimulator->setOperationMode(mode);
                setTrackingMode(TrackingMode::CONTROLLER_TRACKING);
#if ENABLE_HANDTRACKING
                mEmulatorWindow->setRuntimeHandtrackingSuppressed(true);
#endif

                // if in game mode, not reset controller pose
                if (!mControllerKeyOpen) {
                    mControllerSimulator->resetControllerPose();
                }
            } else if (extra == "EYE") {
                dinfo("%s: invoke set tracking mode to EYE_HAND_TRACKING", __func__);
                mHMDSimulator->setOperationMode(OperationMode::EYE_HAND);
                setTrackingMode(TrackingMode::EYE_HAND_TRACKING);
#if ENABLE_HANDTRACKING
                mEmulatorWindow->setRuntimeHandtrackingSuppressed(false);
#endif
                mEyeHandSimulator->resetEyePose();
            }
            break;
        }
        case QtUICommand::OPA_VERTICAL_PAN: {
            mHMDSimulator->setOperationMode(OperationMode::CAMERA_PAN);
            break;
        }
        case QtUICommand::OPA_HORIZONTAL_PAN: {
            mHMDSimulator->setOperationMode(OperationMode::CAMERA_DOLLY);
            break;
        }
        case QtUICommand::OPA_CAMERA_PITCH: {
            mHMDSimulator->setOperationMode(OperationMode::CAMERA_TILT);
            break;
        }
        case QtUICommand::OPA_CAMERA_ROTATION: {
            mHMDSimulator->setOperationMode(OperationMode::CAMERA_ORBIT);
            break;
        }
        case QtUICommand::OPA_CAMERA_RESET: {
            resetCameraPose();
            break;
        }
        default:
            return false;
    }
    return true;
}

bool PicoUiCommandHandle::applySnapshotSelection(SnapshotType snapshotType) {
    const QString avdSettingsFile = avdSettingsFilePath();
    const QString configIniPath = avdConfigIniPath();
    const QString hardwareQemuIniPath = avdHardwareQemuIniPath();
    dinfo("%s: snapshotType=%d, avdSettingsFile=%s, configIniPath=%s, "
          "hardwareQemuIniPath=%s",
          __func__, static_cast<int>(snapshotType),
          avdSettingsFile.toStdString().c_str(),
          configIniPath.toStdString().c_str(),
          hardwareQemuIniPath.toStdString().c_str());
    if (avdSettingsFile.isEmpty() || configIniPath.isEmpty() ||
        hardwareQemuIniPath.isEmpty()) {
        dinfo("%s: skip apply due to empty path", __func__);
        return false;
    }

    const bool forceColdBoot = snapshotType == SnapshotType::None;
    const SaveSnapshotOnExit saveOnExitChoice =
            forceColdBoot ? SaveSnapshotOnExit::Never
                          : SaveSnapshotOnExit::Always;
    dinfo("%s: forceColdBoot=%d, saveOnExitChoice=%d", __func__,
          forceColdBoot, static_cast<int>(saveOnExitChoice));

    QSettings avdSpecificSettings(avdSettingsFile, QSettings::IniFormat);
    avdSpecificSettings.setValue(Ui::Settings::SAVE_SNAPSHOT_ON_EXIT,
                                 static_cast<int>(saveOnExitChoice));
    avdSpecificSettings.setValue(Ui::Settings::SNAPSHOT_TYPE,
                                 static_cast<int>(snapshotType));
    avdSpecificSettings.sync();

    const bool writeSucceeded =
            avdInfo_replaceForceColdBootInConfigIni(
                    getConsoleAgents()->settings->avdInfo(), forceColdBoot) &&
            writeFastbootForceColdBootSetting(hardwareQemuIniPath,
                                              forceColdBoot) &&
            avdSpecificSettings.status() == QSettings::NoError;
    dinfo("%s: avdSettingsStatus=%d, writeSucceeded=%d", __func__,
          static_cast<int>(avdSpecificSettings.status()), writeSucceeded);
    if (!writeSucceeded) {
        dinfo("%s: apply snapshot selection failed", __func__);
        return false;
    }

    dinfo("%s: applyRuntimeSnapshotSelection begin", __func__);
    applyRuntimeSnapshotSelection(snapshotType);
    dinfo("%s: applyRuntimeSnapshotSelection end", __func__);
    return true;
}

SnapshotType PicoUiCommandHandle::currentSnapshotType() const {
    const QString avdSettingsFile = avdSettingsFilePath();
    dinfo("%s: avdSettingsFile=%s", __func__, avdSettingsFile.toStdString().c_str());
    SnapshotType snapshotType = SnapshotType::None;

    if (!avdSettingsFile.isEmpty()) {
        QSettings avdSpecificSettings(avdSettingsFile, QSettings::IniFormat);
        if (avdSpecificSettings.contains(Ui::Settings::SNAPSHOT_TYPE)) {
            const auto storedSnapshotType = static_cast<SnapshotType>(
                    avdSpecificSettings
                            .value(Ui::Settings::SNAPSHOT_TYPE,
                                   static_cast<int>(SnapshotType::None))
                            .toInt());
            if (storedSnapshotType == SnapshotType::Base ||
                storedSnapshotType == SnapshotType::Runtime ||
                storedSnapshotType == SnapshotType::None) {
                snapshotType = storedSnapshotType;
            }
        } else {
            const SaveSnapshotOnExit saveOnExitChoice =
                    static_cast<SaveSnapshotOnExit>(
                            avdSpecificSettings
                                    .value(Ui::Settings::SAVE_SNAPSHOT_ON_EXIT,
                                           static_cast<int>(
                                                   SaveSnapshotOnExit::Never))
                                    .toInt());
            snapshotType = saveOnExitChoice == SaveSnapshotOnExit::Never
                                   ? SnapshotType::None
                                   : SnapshotType::Base;
        }
    }

    const QString configIniPath = avdConfigIniPath();
    dinfo("%s: configIniPath=%s", __func__, configIniPath.toStdString().c_str());
    if (configIniPath.isEmpty()) {
        dinfo("%s: configIniPath is empty, return snapshot type: %d",
              __func__, static_cast<int>(snapshotType));
        return snapshotType;
    }

    IniFile configIniSettings(toStdString(configIniPath));
    dinfo("%s: reading config ini from %s", __func__,
          configIniPath.toStdString().c_str());
    configIniSettings.read();
    const auto forceColdBootValue = configIniSettings.getString(
            kFastbootForceColdBootKey, kIniValueYes);
    const bool forceColdBoot = forceColdBootValue != kIniValueNo;
    if (forceColdBoot) {
        dinfo("%s: forceColdBoot is true, return snapshot type: None", __func__);
        return SnapshotType::None;
    }

    // Preserve backward compatibility with older settings that only stored
    // the save-on-exit preference.
    if (snapshotType == SnapshotType::None) {
        dinfo("%s: snapshotType is None, return snapshot type: Base", __func__);
        return SnapshotType::Base;
    }

    dinfo("%s: return snapshot type: %d", __func__, static_cast<int>(snapshotType));
    return snapshotType;
}

void PicoUiCommandHandle::clearSnapshots(bool waitForCompletion,
                                         std::function<void()> callback) {
    const QString snapshotsPath = avdSnapshotsPath();
    if (snapshotsPath.isEmpty()) {
        return;
    }

    auto deleteSnapshots = [snapshotsPath,
                            callback = std::move(callback),
                            this]() mutable {
        dinfo("clear snapshots: delete default boot");
        androidSnapshot_delete(
                android::snapshot::Quickboot::kDefaultBootSnapshot);

        QDir snapshotsDir(snapshotsPath);
        snapshotsDir.removeRecursively();

        if (callback) {
            callback();
        }
        emit snapshotsCleared();
    };

    if (waitForCompletion) {
        android::base::ThreadLooper::runOnMainLooperAndWaitForCompletion(
                std::move(deleteSnapshots));
        applyRuntimeSnapshotSelection(SnapshotType::None);
    } else {
        android::base::ThreadLooper::runOnMainLooper(std::move(deleteSnapshots));
    }
}

std::pair<int, std::string> PicoUiCommandHandle::graphicsLevelState() {
    using DataPreset = AdvancedSettingsDataManager::GraphicsPreset;

    auto& dataManager = AdvancedSettingsDataManager::instance();
    dataManager.initialize();
    const auto preset = dataManager.appliedGraphicsPreset();
    switch (preset) {
        case DataPreset::SmoothLow:
            return {static_cast<int>(preset), "low"};
        case DataPreset::BalancedMedium:
            return {static_cast<int>(preset), "medium"};
        case DataPreset::HighDefinitionHigh:
            return {static_cast<int>(preset), "high"};
        case DataPreset::Custom:
        default:
            return {static_cast<int>(DataPreset::Custom), "custom"};
    }
}

bool PicoUiCommandHandle::applyGraphicsLevel(int levelIndex) {
    using DataPreset = AdvancedSettingsDataManager::GraphicsPreset;

    DataPreset dataPreset = DataPreset::SmoothLow;
    switch (levelIndex) {
        case 0:
            dataPreset = DataPreset::SmoothLow;
            break;
        case 1:
            dataPreset = DataPreset::BalancedMedium;
            break;
        case 2:
            dataPreset = DataPreset::HighDefinitionHigh;
            break;
        default:
            derror("%s: invalid graphics level index: %d", __func__,
                   levelIndex);
            return false;
    }
    dinfo("%s: apply graphics level: %d", __func__, levelIndex);
    auto& dataManager = AdvancedSettingsDataManager::instance();
    dataManager.initialize();
    dataManager.setPendingGraphicsPreset(dataPreset);
    return dataManager.applyPendingGraphicsChanges();
}

void PicoUiCommandHandle::restartAfterAdvancedSettingsApplied() {
    clearSnapshots(true);
    if (mEmulatorWindow && mEmulatorWindow->toolWindow()) {
        mEmulatorWindow->toolWindow()->on_close_button_clicked();
        return;
    }
    skin_winsys_quit_request();
}

QString PicoUiCommandHandle::avdContentPath() const {
    char* avdContentPath = path_getAvdContentPath(
            getConsoleAgents()->settings->hw()->avd_name);
    if (!avdContentPath) {
        return {};
    }

    const QString result = QString::fromUtf8(avdContentPath);
    free(avdContentPath);
    return result;
}

QString PicoUiCommandHandle::avdConfigIniPath() const {
    const QString contentPath = avdContentPath();
    if (contentPath.isEmpty()) {
        return {};
    }
    return QDir(contentPath).filePath(kConfigIniFileName);
}

QString PicoUiCommandHandle::avdHardwareQemuIniPath() const {
    const QString contentPath = avdContentPath();
    if (contentPath.isEmpty()) {
        return {};
    }
    return QDir(contentPath).filePath(kHardwareQemuIniFileName);
}

QString PicoUiCommandHandle::avdSettingsFilePath() const {
    const QString contentPath = avdContentPath();
    if (contentPath.isEmpty()) {
        return {};
    }
    return contentPath + QString(Ui::Settings::PER_AVD_SETTINGS_NAME);
}

QString PicoUiCommandHandle::avdSnapshotsPath() const {
    const QString contentPath = avdContentPath();
    if (contentPath.isEmpty()) {
        return {};
    }
    return QDir(contentPath).filePath(kSnapshotsDirName);
}

void PicoUiCommandHandle::handleQtKeyEvent(QKeyEvent* event) {
    // "Ctrl+R" and "command+R" is the shortcut key for resetCamera
    if (event->type() == QEvent::KeyPress && event->key() == Qt::Key_R &&
        event->modifiers() == Qt::ControlModifier) {
        resetCameraPose();
        return;
    }

    if (mControllerKeyOpen &&
        mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        mControllerSimulator->handleQtKeyEvent(event);
        return;
    }

    if (!mControllerKeyOpen) {
        mHMDSimulator->handleQtKeyEvent(event);
        if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
            mControllerSimulator->handleQtKeyEvent(event);
        } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
            mEyeHandSimulator->handleQtKeyEvent(event);
        }
    }
}

void PicoUiCommandHandle::handleQtLeaveEvent(QEvent* event) {
    mHMDSimulator->handleQtLeaveEvent(event);
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        mControllerSimulator->handleQtLeaveEvent(event);
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        mEyeHandSimulator->handleQtLeaveEvent(event);
    }
}

void PicoUiCommandHandle::handleQtMouseEvent(QMouseEvent* event) {
    // When the two-hand overlay is visible, it may grab focus/mouse and the HMD
    // path can change internal modes first. Prioritize EyeHand handling to keep
    // gesture mode stable and avoid misclassifying clicks/drags.
    if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING &&
        mEmulatorWindow->getPicoOverlay().isVisible()) {
        mEyeHandSimulator->handleQtMouseEvent(event);
        return;
    }

    mHMDSimulator->handleQtMouseEvent(event);
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        mControllerSimulator->handleQtMouseEvent(event);
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        mEyeHandSimulator->handleQtMouseEvent(event);
    }
}

void PicoUiCommandHandle::handleQtWheelEvent(QWheelEvent* event) {
    mHMDSimulator->handleQtWheelEvent(event);
}

void PicoUiCommandHandle::handleGestureEvent(const QGestureEvent& event) {
    mHMDSimulator->handleGestureEvent(event);
}

void PicoUiCommandHandle::setDisplayMode(DisplayMode mode) {
    mDisplayMode = mode;
    resetCameraPose();
}

PicoControllerSimulator* PicoUiCommandHandle::controllerSimulator() const {
    return mControllerSimulator;
}

PicoHMDSimulator* PicoUiCommandHandle::hmdSimulator() const {
    return mHMDSimulator;
}

PicoEyeHandSimulator* PicoUiCommandHandle::eyeHandSimulator() const {
    return mEyeHandSimulator;
}

bool PicoUiCommandHandle::requestGuestScreenPower(bool screenOn) {
    auto* const picoPipe = getConsoleAgents()->picopipe;
    if (!picoPipe) {
        derror("%s: picopipe unavailable", __func__);
        return false;
    }

    const HostCommand hostCommand{
            HostCommandType::SET_SCREEN_STATE,
            screenOn ? 1 : 0,
    };
    picoPipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCommand),
            sizeof(hostCommand));
    dinfo("%s: SET_SCREEN_STATE=%d", __func__, screenOn ? 1 : 0);
    return true;
}

QJsonObject PicoUiCommandHandle::handModelVisibilityState() const {
    QJsonObject state;
    state.insert("requestedMode", mHandModelVisibilityMode);
    state.insert("guestAcknowledged", false);
#if ENABLE_HANDTRACKING
    const bool tracking = HandRuntimeConfig::isGuestHandtrackingEnabled();
    const bool model = HandRuntimeConfig::isHandSkeletonOverlayEnabled();
    const bool visible = mHandModelVisibilityMode == "show" ||
            (mHandModelVisibilityMode == "auto" && tracking && model);
    state.insert("supported", true);
    state.insert("effectiveVisible", visible);
    state.insert("configuredTrackingEnabled", tracking);
    state.insert("configuredModelVisible", model);
    state.insert("configuredHostTrackingEnabled",
                 HandRuntimeConfig::isHostHandtrackingEnabled());
#else
    state.insert("supported", false);
    state.insert("effectiveVisible", false);
#endif
    return state;
}

bool PicoUiCommandHandle::setHandModelVisibilityMode(const QString& mode,
                                                    QString* error) {
    if (mode != "auto" && mode != "show" && mode != "hide") {
        if (error) *error = QStringLiteral("mode must be auto, show or hide");
        return false;
    }
#if ENABLE_HANDTRACKING
    if (!getConsoleAgents()->picopipe) {
        if (error) *error = QStringLiteral("picopipe unavailable");
        return false;
    }
    mHandModelVisibilityMode = mode;
    syncGuestHandModelVisibility();
    return true;
#else
    if (error) *error = QStringLiteral("hand model visibility is unavailable");
    return false;
#endif
}

void PicoUiCommandHandle::syncGuestHandModelVisibility() {
#if ENABLE_HANDTRACKING
    auto* const picoPipe = getConsoleAgents()->picopipe;
    if (!picoPipe) {
        derror("%s: picopipe unavailable", __func__);
        return;
    }

    // Temporary input suppression must not change the persisted display choice.
    const bool visible =
            handModelVisibilityState().value("effectiveVisible").toBool();
    const HostCommand hostCommand{
            HostCommandType::SET_HAND_MODEL_VISIBLE,
            visible ? 1 : 0,
    };
    picoPipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCommand),
            sizeof(hostCommand));
    dinfo("%s: SET_HAND_MODEL_VISIBLE=%d", __func__, visible ? 1 : 0);
#endif
}

void PicoUiCommandHandle::requestInputLanguageSwitch() {
    auto* const picoPipe = getConsoleAgents()->picopipe;
    if (!picoPipe) {
        derror("%s: picopipe unavailable", __func__);
        return;
    }

    const HostCommand command{
            HostCommandType::SWITCH_IME_LANGUAGE,
            0,
    };
    picoPipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&command),
            sizeof(command));
    dinfo("%s: SWITCH_IME_LANGUAGE", __func__);
}

void PicoUiCommandHandle::requestDebugUiConfig() {
    HostCommand hostCmd{
            HostCommandType::GET_SYSTEM_PROP_CONFIG,
    };
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}

void PicoUiCommandHandle::slot_handleGuestCommand(GuestCommand guestCmd) {
    auto cmdType = static_cast<GuestCommandType>(guestCmd.type);
    switch (cmdType) {
        case GuestCommandType::PICO_SERVICE_STARTED: {
            dinfo("%s: cmd=PICO_SERVICE_STARTED", __func__);
            // init controller button status
            mEmulatorWindow->bottomToolWindow()->initButtonsStatus();
            // reset rom tracking mode
            setTrackingMode(mTrackingMode);
            // reset camera and default scene
            mEmulatorWindow->leftToolWindow()->resetSceneMode();
            // clear user settings
            if (mEmulatorWindow->extendWindowIsExist()) {
                dinfo("extendWindowIsExist");
                // clear DebugUI config
                mEmulatorWindow->picoExtendedWindow()->clearDebugUIConfig();
                // reset fov to default value
                mEmulatorWindow->picoExtendedWindow()->resetFov(DEFAULT_HORIZONTAL_FOV);
            }
#if ENABLE_HANDTRACKING
            reportStartupHandTrackingTrackingEvent();
#endif
            requestDebugUiConfig();
            // Replay the latest setting after each guest service start/restart.
            syncGuestHandModelVisibility();
            break;
        }
        case GuestCommandType::GET_CURRENT_FOV: {
            dinfo("%s: GET_CURRENT_FOV, ConfigFOV %f", __func__, guestCmd.float_value);
#if ENABLE_HANDTRACKING
            HandRuntimeConfig::setHFovDeg((double)guestCmd.float_value);
#endif
            break;
        }
        case GuestCommandType::SWITCH_TO_CONTROLLER_TRACKING: {
            dinfo("%s: SWITCH_TO_CONTROLLER_TRACKING", __func__);
            setTrackingMode(TrackingMode::CONTROLLER_TRACKING);
            if (mOnlineHand == EmuHand::LEFT_HAND) {
                mEmulatorWindow->bottomToolWindow()->switchTrackingMode(0);
            } else if (mOnlineHand == EmuHand::RIGHT_HAND) {
                mEmulatorWindow->bottomToolWindow()->switchTrackingMode(1);
            }
            break;
        }
        case GuestCommandType::SWITCH_TO_EYE_TRACKING: {
            dinfo("%s: SWITCH_TO_EYE_TRACKING", __func__);
            setTrackingMode(TrackingMode::EYE_HAND_TRACKING);
            mEmulatorWindow->bottomToolWindow()->switchTrackingMode(2);
            break;
        }
        case GuestCommandType::KEYBOARD_TO_INPUT: {
            dinfo("%s: KEYBOARD_TO_INPUT", __func__);
            keyboardInputOpen = true;
            break;
        }
        case GuestCommandType::KEYBOARD_TO_CAMERACONTROL: {
            dinfo("%s: KEYBOARD_TO_CAMERACONTROL", __func__);
            keyboardInputOpen = false;
            break;
        }
        case GuestCommandType::IMMERSIVE_MODE_ENABLE: {
            dinfo("%s: IMMERSIVE_MODE_ENABLE", __func__);
            mEmulatorWindow->leftToolWindow()->setImmersiveState(true);
            break;
        }
        case GuestCommandType::IMMERSIVE_MODE_DISABLE: {
            dinfo("%s: IMMERSIVE_MODE_DISABLE", __func__);
            mEmulatorWindow->leftToolWindow()->setImmersiveState(false);
            break;
        }
        case GuestCommandType::FINISH_SYSTEM_SYNC: {
            dinfo("%s: FINISH_SYSTEM_SYNC", __func__);
            mEmulatorWindow->containerWindow()->setSystemSyncStatus(true);
            break;
        }
        case GuestCommandType::VSYNC_ADJUST_ENABLED: {
            bool isEnabled = guestCmd.int_value != 0;
            dinfo("GetGuestCmd: VSYNC_ADJUST_ENABLED %d", isEnabled);
            mEmulatorWindow->containerWindow()->setVsyncAdjustEnabled(isEnabled);
            break;
        }
        case GuestCommandType::SYSTEM_PROP_CONFIG: {
            dinfo("%s: SYSTEM_PROP_CONFIG", __func__);
            static bool sHasReportedSystemPropConfig = false;
            const bool shouldReportSystemPropConfig = !sHasReportedSystemPropConfig;
            QMap<QString, QString> keyValues;

            constexpr int kDebugUiEntrySize = sizeof(int32_t) * 2;
            auto* const extendedWindow = mEmulatorWindow->extendWindowIsExist()
                                                 ? mEmulatorWindow->picoExtendedWindow()
                                                 : nullptr;
            for (int i = static_cast<int>(SystemPropType::UI_AUDIO);
                 i <= static_cast<int>(SystemPropType::RESOLUTION_LEVEL); ++i) {
                const int entryOffset = i * kDebugUiEntrySize;
                int32_t fields[2] = {};
                memcpy(fields, guestCmd.raw + entryOffset, sizeof(fields));
                const auto key = static_cast<SystemPropType>(fields[0]);
                const int32_t value = fields[1];
                dinfo("%s: DEBUG_UI_CONFIG_DATA key=%d, value=%d",
                      __func__, static_cast<int>(key), value);
                switch (key) {
                    case SystemPropType::GRAPHIC_2D_HD:
                    case SystemPropType::MSAA_LEVEL:
                    case SystemPropType::RESOLUTION_LEVEL:
                        if (shouldReportSystemPropConfig) {
                            appendGraphicSettingTrackingEvent(&keyValues, key,
                                                              value);
                        }
                        AdvancedSettingsDataManager::instance()
                                .updateRomGraphicsProperty(key, value);
                        break;
                    default:
                        if (extendedWindow) {
                            extendedWindow->setDebugUICheckState(key, value != 0);
                        }
                        break;
                }
            }
            if (!keyValues.isEmpty()) {
                appendStartupVmConfigTrackingEvent(&keyValues);
                sendTrackingEvent(2, keyValues);
                sHasReportedSystemPropConfig = true;
            }
            
            break;
        }
        case GuestCommandType::SCREEN_STATUS_CHANGED: {
            const bool screenOn = guestCmd.int_value != 0;
            dinfo("%s: SCREEN_STATUS_CHANGED=%d", __func__, screenOn);
            mEmulatorWindow->handleGuestDisplayStateChanged(screenOn);
            break;
        }
        case GuestCommandType::RENDER_TYPE_CHANGED: {
            dinfo("%s: RENDER_TYPE_CHANGED value=%d", __func__, guestCmd.int_value);
            mEmulatorWindow->picoExtendedWindow()->setRenderType(guestCmd.int_value);
            break;
        }
        case GuestCommandType::IME_LANGUAGE_CHANGED: {
            const auto* const payload =
                    reinterpret_cast<const char*>(guestCmd.raw);
            const auto* const terminator = static_cast<const char*>(
                    memchr(payload, '\0', sizeof(guestCmd.raw)));
            if (!terminator) {
                derror("%s: IME_LANGUAGE_CHANGED payload is not terminated",
                       __func__);
                break;
            }
            const int payloadSize = static_cast<int>(terminator - payload);
            const QString text = QString::fromUtf8(payload, payloadSize);
            dinfo("%s: IME_LANGUAGE_CHANGED language=%s", __func__,
                  payload);
            mEmulatorWindow->leftToolWindow()->setInputLanguageText(text);
            break;
        }
        default:
            break;
    }
}

void PicoUiCommandHandle::backToHomePage(bool down) {
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        D("%s: down:%d, controller tracking mode\n", __func__, down);
        mControllerSimulator->forwardControllerKey(
                static_cast<int32_t>(mOnlineHand),
                static_cast<int32_t>(HookkeyType::HOOKKEY_HOME),
                static_cast<int32_t>(down));
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        D("%s: down:%d, eye-hand tracking mode\n", __func__, down);
        mEyeHandSimulator->forwardHomeEvent(down);
    }
}

void PicoUiCommandHandle::resetCameraPose() {
    dinfo("resetCameraPose mTrackingMode=%d", mTrackingMode);
    mHMDSimulator->resetCameraPose();
    if (mTrackingMode == TrackingMode::CONTROLLER_TRACKING) {
        // reset controller pose
        mControllerSimulator->resetControllerPose();
        mControllerSimulator->resetLocalTransform();
    } else if (mTrackingMode == TrackingMode::EYE_HAND_TRACKING) {
        // reset eye-hand pose
        mEyeHandSimulator->resetEyePose();
        mEyeHandSimulator->resetLocalTransform();
    }
};

bool PicoUiCommandHandle::switchEmulatorScene(int sceneIndex) {
    return SceneDataManager::instance().setScene(sceneIndex);
}

bool PicoUiCommandHandle::setCustomScene(const QString& imagePath,
                                         QString* errorMessage) {
    auto& sceneManager = SceneDataManager::instance();
    if (!sceneManager.prepareCustomScene(imagePath, errorMessage)) {
        return false;
    }
    return sceneManager.startCustomScenePush(errorMessage);
}

int PicoUiCommandHandle::sceneState() const {
    return SceneDataManager::instance().currentScene();
}

int PicoUiCommandHandle::sceneCodeForName(const QString& name) const {
    return SceneDataManager::instance().sceneCodeForName(name);
}

QString PicoUiCommandHandle::sceneNameForCode(int sceneCode) const {
    return SceneDataManager::instance().sceneNameForCode(sceneCode);
}

void PicoUiCommandHandle::setTrackingMode(TrackingMode mode) {
    dinfo("%s: mode=%d", __func__, mode);
    if (mode == TrackingMode::UNKNOWN) {
        derror("%s: mode is UNKNOWN ", __func__);
        return;
    }

    mTrackingMode = mode;
    // set PICO OS tracking mode
    HostCommand hostCmd;
    if (mode == TrackingMode::EYE_HAND_TRACKING) {
        // notify guest to start eye-hand tracking
        hostCmd = {
                HostCommandType::START_EYEHAND_TRACKING,
                static_cast<int32_t>(mControllerKeyOpen ? EmuHand::BOTH_HAND
                                                       : mOnlineHand),
        };
    } else if (mode == TrackingMode::CONTROLLER_TRACKING) {
        // notify guest to start controller tracking
        hostCmd = {
                HostCommandType::START_CONTROLLER_TRACKING,
                static_cast<int32_t>(mControllerKeyOpen ? EmuHand::BOTH_HAND
                                                       : mOnlineHand),
        };
    }
    // send host command to guest
    getConsoleAgents()->picopipe->sendGuestPicoemuContents(
            "emuqtcommand", reinterpret_cast<const uint8_t*>(&hostCmd),
            sizeof(hostCmd));
}
