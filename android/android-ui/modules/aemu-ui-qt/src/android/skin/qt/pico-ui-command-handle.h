/*
 *  PICO UI COMMAND HANDLE
 *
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
#pragma once

#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/qt-ui-commands.h"
#include "android/skin/qt/qt-settings.h"

#include <QEvent>
#include <QGestureEvent>
#include <QKeyEvent>
#include <QJsonValue>
#include <QJsonObject>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QObject>
#include <QQuaternion>
#include <QVector3D>
#include <QWheelEvent>

#include <functional>
#include <memory>
#include <string>
#include <utility>

class EmulatorQtWindow;
class PicoControllerSimulator;
class PicoHMDSimulator;
class PicoEyeHandSimulator;

class PicoUiCommandHandle : public QObject {
    Q_OBJECT
public:
    PicoUiCommandHandle(EmulatorQtWindow* emulatorWindow, QObject* parent);
    ~PicoUiCommandHandle();

    // 统一执行命令；Test Server 传入 data 接收结果，UI 调用不传 data。
    bool handleUICommand(QtUICommand cmd,
                         std::string extra = "",
                         QJsonObject* data = nullptr, QString* error = nullptr);
    // Test Server 专用入口：映射名称，转发字符串参数。
    bool handleTestServerCommand(const QString& command,
                                 const QJsonValue& extra,
                                 QJsonObject& data, QString* error);

    void handleQtKeyEvent(QKeyEvent* event);
    void handleQtLeaveEvent(QEvent* event);
    void handleQtMouseEvent(QMouseEvent* event);
    void handleQtWheelEvent(QWheelEvent* event);
    void handleGestureEvent(const QGestureEvent& event);
    bool requestGuestScreenPower(bool screenOn);
    void syncGuestHandModelVisibility();
    QJsonObject handModelVisibilityState() const;
    bool setHandModelVisibilityMode(const QString& mode, QString* error);
    void requestInputLanguageSwitch();

    bool isKeyboardInputOpen() { return keyboardInputOpen; }
    bool isControllerKeyOpen() { return mControllerKeyOpen; }
    bool isStartedFromIDE() { return startedFromIDE; }
    DisplayMode displayMode() const { return mDisplayMode; }
    EmuHand onlineHand() const { return mOnlineHand; }
    TrackingMode trackingMode() const { return mTrackingMode; }

    void setDisplayMode(DisplayMode mode);
    PicoControllerSimulator* controllerSimulator() const;
    PicoEyeHandSimulator* eyeHandSimulator() const;
    PicoHMDSimulator* hmdSimulator() const;
    Ui::Settings::SnapshotType currentSnapshotType() const;
    bool applySnapshotSelection(Ui::Settings::SnapshotType snapshotType);
    void clearSnapshots(bool waitForCompletion,
                        std::function<void()> callback = nullptr);
    std::pair<int, std::string> graphicsLevelState();
    bool applyGraphicsLevel(int levelIndex);
    int sceneState() const;
    int sceneCodeForName(const QString& name) const;
    QString sceneNameForCode(int sceneCode) const;
    bool switchEmulatorScene(int sceneIndex);
    bool setCustomScene(const QString& imagePath, QString* errorMessage);
    void restartAfterAdvancedSettingsApplied();

signals:
    void handleGuestCommand(GuestCommand cmd);
    void snapshotsCleared();

private slots:
    void slot_handleGuestCommand(GuestCommand cmd);

private:
    QString avdContentPath() const;
    QString avdConfigIniPath() const;
    QString avdHardwareQemuIniPath() const;
    QString avdSettingsFilePath() const;
    QString avdSnapshotsPath() const;
    void backToHomePage(bool down);
    void requestDebugUiConfig();
    void resetCameraPose();
    void setTrackingMode(TrackingMode mode);

private:
    EmulatorQtWindow* mEmulatorWindow;
    PicoControllerSimulator* mControllerSimulator;
    PicoEyeHandSimulator* mEyeHandSimulator;
    PicoHMDSimulator* mHMDSimulator;

    bool keyboardInputOpen = false;
    bool mControllerKeyOpen = false;
    bool startedFromIDE = false;
    DisplayMode mDisplayMode = DisplayMode::RIGHT_EYE;
    EmuHand mOnlineHand = EmuHand::RIGHT_HAND;
    TrackingMode mTrackingMode = TrackingMode::UNKNOWN;
    // Process-local display override; never changes tracking or saved settings.
    QString mHandModelVisibilityMode = QStringLiteral("auto");
};
