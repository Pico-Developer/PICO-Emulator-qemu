/*
 *  PICO Emulator Overlay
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

#include <QFrame>
#include <QPoint>

class EmulatorContainer;
class EmulatorQtWindow;
class QPainter;

// A frameless, translucent overlay used by Pico eye-hand simulation.
//
// It renders the two-handed gesture markers (primary/secondary touch points and
// the gesture center) and, in resize mode, renders the resize preview box.
class PicoEmulatorOverlay : public QFrame {
    Q_OBJECT

public:
    explicit PicoEmulatorOverlay(EmulatorQtWindow* emulatorWindow,
                                 EmulatorContainer* container);
    ~PicoEmulatorOverlay() override;

    void focusOutEvent(QFocusEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;

    // Enters two-handed gesture overlay mode.
    //
    // If |centerTouches| is true, |centerPosition| is treated as the gesture
    // center in overlay coordinates. Otherwise the current mouse position is
    // used as the center and the cursor may be repositioned to create an
    // initial distance between the touch points.
    void showForTwoHanded(bool centerTouches, QPoint centerPosition);

    // Enters resize overlay mode. |whichCorner| matches the emulator's resize
    // handle corner index used by the caller.
    void showForResize(int whichCorner);

    // Triggers a repaint for resize mode.
    void paintForResize(int mouseX, int mouseY);

    // Whether the overlay is in a non-hidden mode.
    bool isVisible() const;

public slots:
    // Hides the overlay. In two-handed mode, also releases any synthesized
    // touch points and optionally restores the cursor position.
    void hide();

private:
    void hideAndFocusContainer();
    void drawResizeBox(QPainter* painter, int alpha);
    void drawTwoHandedGesture(QPainter* painter);

    void updateTwoHandedTouchPoints();
    QPoint primaryTouchPoint() const;
    QPoint secondaryTouchPoint() const;

    EmulatorQtWindow* mEmulatorWindow = nullptr;
    EmulatorContainer* mContainer = nullptr;

    // Two-handed gesture state, in overlay coordinates.
    QPoint mTwoHandedCenter{-1, -1};
    QPoint mPrimaryTouchPoint{-1, -1};
    QPoint mSecondaryTouchPoint{-1, -1};
    QPoint mLastMousePos{-1, -1};

    // If true, hide() restores the cursor to the gesture center.
    bool mTwoHandedCenterIsMousePosition = false;

    // If true, hide() generates "up" events for both touch points.
    bool mReleaseOnClose = false;
    int mResizeCorner = 0;

    enum class OverlayMode {
        Hidden,
        TwoHanded,
        Resize,
    };
    OverlayMode mMode = OverlayMode::Hidden;
};
