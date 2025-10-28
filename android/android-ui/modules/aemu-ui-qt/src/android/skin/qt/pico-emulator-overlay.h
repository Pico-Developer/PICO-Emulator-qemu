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

#include "aemu/base/memory/OnDemand.h"

#include <QFrame>
#include <QObject>
#include <QRubberBand>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>
#include <QtCore>

#include <functional>

class EmulatorQtWindow;
class EmulatorContainer;

class PicoEmulatorOverlay : public QFrame {
    Q_OBJECT

public:
    explicit PicoEmulatorOverlay(EmulatorQtWindow* window,
                                 EmulatorContainer* container);
    virtual ~PicoEmulatorOverlay();

    void focusOutEvent(QFocusEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void paintEvent(QPaintEvent* e) override;
    void showEvent(QShowEvent* event) override;

    void showForTwoHanded(bool centerTouches, QPoint centerPosition);
    void showForResize(int whichCorner);
    void paintForResize(int mouseX, int mouseY);

    bool isVisible() const;
public slots:
    void hide();

private slots:
    void slot_animationValueChanged(const QVariant& value);

private:
    void hideAndFocusContainer();
    void drawResizeBox(QPainter* painter, int alpha);

    void updateTouchPoints(QMouseEvent* event);
    QPoint primaryPinchPoint() const;
    QPoint secondaryPinchPoint() const;

    EmulatorQtWindow* mEmulatorWindow;
    EmulatorContainer* mContainer;

    // TwoHanded-related members
    // TwoHanded animation values
    // (lazy load resources and resource-dependent values)
    struct TwoHandedResources {
        TwoHandedResources(const QString& centerImgPath,
                           const QString& touchImgPath,
                           float dpr);
        QImage centerImage;
        QImage touchImage;
        int centerImageRadius;
        int touchImageRadius;
    };
    android::base::MemberOnDemandT<TwoHandedResources, QString, QString, float>
            mTwoHandedResources;
    QPoint mTwoHandedCenter;
    QPoint mPrimaryTouchPoint;
    QPoint mSecondaryTouchPoint;
    QPoint mLastMousePos;
    bool mReleaseOnClose;
    int mPaintFrameCount = 0;
    int mResizeCorner;

    QVariantAnimation mTouchPointAnimation;
    double mLerpValue;

    // Ensure the overlay is never being used for more than one function
    enum class OverlayMode {
        Hidden,
        TwoHanded,
        Resize,
    } mMode;
};
