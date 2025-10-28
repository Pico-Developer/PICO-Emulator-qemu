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

#include <QEvent>
#include <QGestureEvent>
#include <QKeyEvent>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QObject>
#include <QQuaternion>
#include <QVector3D>
#include <QWheelEvent>

#include <memory>

class EmulatorQtWindow;
class PicoControllerSimulator;
class PicoHMDSimulator;
class PicoEyeHandSimulator;

class PicoUiCommandHandle : public QObject {
    Q_OBJECT
public:
    PicoUiCommandHandle(EmulatorQtWindow* emulatorWindow, QObject* parent);
    ~PicoUiCommandHandle();

    void handleUICommand(QtUICommand cmd, std::string extra = "") {
        handleUICommand(cmd, true, extra);
        handleUICommand(cmd, false, extra);
    }
    void handleUICommand(QtUICommand cmd, bool down, std::string extra = "");

    void handleQtKeyEvent(QKeyEvent* event);
    void handleQtLeaveEvent(QEvent* event);
    void handleQtMouseEvent(QMouseEvent* event);
    void handleQtWheelEvent(QWheelEvent* event);
    void handleGestureEvent(const QGestureEvent& event);

    bool isKeyboardInputOpen() { return keyboardInputOpen; }
    bool isControllerKeyOpen() { return controllerKeyOpen; }
    bool isStartedFromIDE() { return startedFromIDE; }
    DisplayMode displayMode() const { return mDisplayMode; }
    EmuHand onlineHand() const { return mOnlineHand; }
    TrackingMode trackingMode() const { return mTrackingMode; }

    PicoControllerSimulator* controllerSimulator() const;
    PicoEyeHandSimulator* eyeHandSimulator() const;
    PicoHMDSimulator* hmdSimulator() const;

signals:
    void handleGuestCommand(GuestCommand cmd);

private slots:
    void slot_handleGuestCommand(GuestCommand cmd);

private:
    void backToHomePage(bool down);
    void resetCameraPose();
    void resetTrackingMode();
    void runAdbCommand(const std::string& theme,
                       const std::vector<std::string>& args);
    void setTrackingMode(TrackingMode mode);
    void switchEmulatorScene();

private:
    EmulatorQtWindow* mEmulatorWindow;
    PicoControllerSimulator* mControllerSimulator;
    PicoEyeHandSimulator* mEyeHandSimulator;
    PicoHMDSimulator* mHMDSimulator;

    bool keyboardInputOpen = false;
    bool controllerKeyOpen = false;
    bool startedFromIDE = false;
    DisplayMode mDisplayMode = DisplayMode::RIGHT_EYE;
    EmuHand mOnlineHand = EmuHand::RIGHT_HAND;
    TrackingMode mTrackingMode = TrackingMode::UNKNOWN;
};
