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

#include "android/skin/qt/pico-emulator-overlay.h"

#include <QApplication>
#include "android/console.h"
#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/tool-window.h"
#include "host-common/hw-config-helper.h"
#include "host-common/hw-config.h"

#include <QWindow>

// The RGB values for the "resize" rectangle
// 绿色
// #define RESIZE_RGB 0x01, 0xBE, 0xA4
// 紫色
#define RESIZE_RGB 0x93, 0x70, 0xDB

PicoEmulatorOverlay::TwoHandedResources::TwoHandedResources(
        const QString& centerImgPath,
        const QString& touchImgPath,
        float dpr) {
    centerImage.load(centerImgPath);
    touchImage.load(touchImgPath);

    if (dpr > 1.5f) {
        centerImage.setDevicePixelRatio(dpr);
        touchImage.setDevicePixelRatio(dpr);
    }

    centerImageRadius = centerImage.width() / dpr;
    touchImageRadius = touchImage.width() / dpr;
}

PicoEmulatorOverlay::PicoEmulatorOverlay(EmulatorQtWindow* window,
                                         EmulatorContainer* container)
    : QFrame(container),
      mEmulatorWindow(window),
      mContainer(container),
      mTwoHandedResources([this] {
          float dpr = devicePixelRatioF();
          if (dpr >= 1.5f) {
              return std::make_tuple(":/multitouch/center_point_2x",
                                     ":/multitouch/touch_point_2x", dpr);
          } else {
              return std::make_tuple(":/multitouch/center_point",
                                     ":/multitouch/touch_point", dpr);
          }
      }),
      mTwoHandedCenter(-1, -1),
      mPrimaryTouchPoint(-1, -1),
      mSecondaryTouchPoint(-1, -1),
      mReleaseOnClose(false),
      mLerpValue(1),
      mMode(OverlayMode::Hidden) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::Tool);
    setAttribute(Qt::WA_TranslucentBackground);

// Without the hint below, X11 window systems will prevent this window from
// being moved into a position where it is not fully visible. It is required
// so that when the emulator container is moved partially offscreen, this
// overlay is "permitted" to follow it offscreen.
#ifdef __linux__
    setWindowFlags(windowFlags() | Qt::X11BypassWindowManagerHint);
#endif
    mTouchPointAnimation.setStartValue(0);
    mTouchPointAnimation.setEndValue(250);
    mTouchPointAnimation.setEasingCurve(QEasingCurve::OutQuint);
    QObject::connect(&mTouchPointAnimation, SIGNAL(valueChanged(QVariant)),
                     this, SLOT(slot_animationValueChanged(QVariant)));
}

PicoEmulatorOverlay::~PicoEmulatorOverlay() {}

void PicoEmulatorOverlay::focusOutEvent(QFocusEvent* event) {
    if (mMode == OverlayMode::TwoHanded) {
        hideAndFocusContainer();
    }
    QFrame::focusOutEvent(event);
}

void PicoEmulatorOverlay::hideEvent(QHideEvent* event) {
    // No rubber band to hide anymore
}

void PicoEmulatorOverlay::keyPressEvent(QKeyEvent* event) {
    mEmulatorWindow->keyPressEvent(event);
}

void PicoEmulatorOverlay::keyReleaseEvent(QKeyEvent* event) {
#if __APPLE__
    auto hideKey = Qt::Key_Meta;
#else
    auto hideKey = Qt::Key_Control;
#endif
    if (event->key() == hideKey || event->key() == Qt::Key_Shift) {
        hideAndFocusContainer();
    } else {
        mEmulatorWindow->keyReleaseEvent(event);
    }
}

void PicoEmulatorOverlay::mouseMoveEvent(QMouseEvent* event) {
    if (mMode == OverlayMode::TwoHanded || mMode == OverlayMode::Resize) {
        mLastMousePos = event->pos();
        updateTouchPoints(event);
        update();
    }

    auto pos = mEmulatorWindow->mapFromGlobal(event->globalPos());
    if (mEmulatorWindow->rect().contains(pos)) {
#if __APPLE__
        QMouseEvent* newEvent = new QMouseEvent(
                event->type(), pos, event->globalPos(), Qt::LeftButton,
                Qt::LeftButton, event->modifiers());
#else
        QMouseEvent* newEvent = new QMouseEvent(
                event->type(), pos, event->globalPos(), event->button(),
                event->buttons(), event->modifiers());
#endif
        mEmulatorWindow->mouseMoveEvent(newEvent);
    }
}

void PicoEmulatorOverlay::mousePressEvent(QMouseEvent* event) {
    if (mMode == OverlayMode::TwoHanded) {
        if (!androidHwConfig_isScreenMultiTouch(
                    getConsoleAgents()->settings->hw())) {
            showErrorDialog(tr("Your virtual device is not configured for "
                               "multi-touch input."),
                            tr("Multi-touch"));
        } else {
            mReleaseOnClose = true;
        }
    }

    auto pos = mEmulatorWindow->mapFromGlobal(event->globalPos());
    if (mEmulatorWindow->rect().contains(pos)) {
#if __APPLE__
        QMouseEvent* newEvent = new QMouseEvent(
                event->type(), pos, event->globalPos(), Qt::LeftButton,
                Qt::LeftButton, event->modifiers());
#else
        QMouseEvent* newEvent = new QMouseEvent(
                event->type(), pos, event->globalPos(), event->button(),
                event->buttons(), event->modifiers());
#endif
        mEmulatorWindow->mousePressEvent(newEvent);
    }
}

void PicoEmulatorOverlay::mouseReleaseEvent(QMouseEvent* event) {
    auto pos = mEmulatorWindow->mapFromGlobal(event->globalPos());
    if (mEmulatorWindow->rect().contains(pos)) {
#if __APPLE__
        QMouseEvent* newEvent = new QMouseEvent(
                event->type(), pos, event->globalPos(), Qt::LeftButton,
                Qt::LeftButton, event->modifiers());
#else
        QMouseEvent* newEvent = new QMouseEvent(
                event->type(), pos, event->globalPos(), event->button(),
                event->buttons(), event->modifiers());
#endif
        mEmulatorWindow->mouseReleaseEvent(newEvent);
    }
}

void PicoEmulatorOverlay::moveEvent(QMoveEvent* event) {
    if (mMode == OverlayMode::TwoHanded || mMode == OverlayMode::Resize) {
        hideAndFocusContainer();
    }
}

void PicoEmulatorOverlay::paintEvent(QPaintEvent* e) {
    mPaintFrameCount++;
    int alpha = 0;
// On OSX, this threshold is 12, so make alpha 13.
// On Windows, this threshold is 0, so make alpha 1.
// On Linux, this threshold is 0.
#if __APPLE__
    if (alpha < 13)
        alpha = 13;
#elif _WIN32
    if (alpha < 1)
        alpha = 1;
#endif

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    if (mMode == OverlayMode::Resize) {
        // Draw the dashed-line box to show how big the resized window will be
        drawResizeBox(&painter, alpha);
        return;
    }

    QRect bg(QPoint(0, 0), size());
    painter.fillRect(bg, QColor(255, 255, 255, alpha));

    if (mMode == OverlayMode::TwoHanded) {
#if __APPLE__
        // macOS 前两帧只重置 alpha 通道，不绘制图像
        if (mPaintFrameCount <= 2) {
            return;
        }
#endif
        const auto& mtRes = mTwoHandedResources.get();

        double lerpValue = mLerpValue;
        QPoint primaryPoint = lerpValue * primaryPinchPoint();
        QPoint secondaryPoint = lerpValue * secondaryPinchPoint();

        painter.translate(-mtRes.touchImageRadius / 2,
                          -mtRes.touchImageRadius / 2);
        painter.drawImage(primaryPoint, mtRes.touchImage);
        painter.drawImage(secondaryPoint, mtRes.touchImage);
        painter.resetTransform();

        painter.setOpacity(lerpValue);
        painter.translate(-mtRes.centerImageRadius / 2,
                          -mtRes.centerImageRadius / 2);
        painter.drawImage(mTwoHandedCenter, mtRes.centerImage);
        painter.resetTransform();

        painter.setOpacity(.67 * lerpValue);
        painter.setPen(QPen(QColor("#9370DB")));

        QLineF lineToOne = QLineF(QPoint(), primaryPoint - mTwoHandedCenter);
        if (lineToOne.length() > mtRes.touchImageRadius) {
            QPointF delta = (lineToOne.unitVector().p2() *
                             (mtRes.touchImageRadius / 2));
            painter.drawLine(
                    QLineF(mTwoHandedCenter + delta, primaryPoint - delta));
        }

        QLineF lineToTwo = QLineF(QPoint(), secondaryPoint - mTwoHandedCenter);
        if (lineToTwo.length() > mtRes.touchImageRadius) {
            QPointF delta = (lineToTwo.unitVector().p2() *
                             (mtRes.touchImageRadius / 2));
            painter.drawLine(
                    QLineF(mTwoHandedCenter + delta, secondaryPoint - delta));
        }
    }
}

void PicoEmulatorOverlay::showEvent(QShowEvent* event) {
    setFocus();
    activateWindow();
}

void PicoEmulatorOverlay::showForTwoHanded(bool centerTouches,
                                           QPoint centerPosition) {
    if (mMode != OverlayMode::Hidden) {
        dwarning("%s: %d, mMode: %d != OverlayMode::Hidden", __func__, __LINE__,
                 mMode);
        return;
    }

    if (!geometry().contains(QCursor::pos()))
        return;

    // Show and render the frame once before the mode is changed.
    // This ensures that the first frame of the overlay that is rendered *does
    // not* show the center point, as this has adverse effects on OSX (it seems
    // to corrupt the alpha portion of the color buffer, leaving the original
    // location of the point with a different alpha, resulting in a shadow).
    show();
    update();

    mMode = OverlayMode::TwoHanded;
    setCursor(Qt::BlankCursor);
    setMouseTracking(true);

    QPoint mousePosition = mapFromGlobal(QCursor::pos());
    mPrimaryTouchPoint = mousePosition;
    mTwoHandedCenter = centerTouches ? centerPosition : mousePosition;
    mSecondaryTouchPoint = secondaryPinchPoint();
    mLastMousePos = mousePosition;
    mPaintFrameCount = 0;
}

void PicoEmulatorOverlay::showForResize(int whichCorner) {
    QRect screenGeo;
    auto newScreen = window()->windowHandle()
                             ? window()->windowHandle()->screen()
                             : nullptr;
    if (!newScreen) {
        // No active screen!
        return;
    }
    screenGeo = newScreen->geometry();

    // Set this widget to the full screen
    setGeometry(screenGeo);

    // Show and render the frame once before the mode is changed.
    // This ensures that the first frame of the overlay that is rendered *does
    // not* show the center point, as this has adverse effects on OSX (it seems
    // to corrupt the alpha portion of the color buffer, leaving the original
    // location of the point with a different alpha, resulting in a shadow).
    show();
    update();

    mMode = OverlayMode::Resize;

    QPoint mousePosition = QCursor::pos();

    mResizeCorner = whichCorner;
    mLastMousePos = mousePosition;
    mPaintFrameCount = 0;
}

// Draw a dashed-line box to indicate how big the resized
// window will be. The box retains the aspect ratio that
// the AVD has.
void PicoEmulatorOverlay::drawResizeBox(QPainter* painter, int alpha) {
    QSize overlaySize = size();
    QRect bg(QPoint(0, 0), overlaySize);
    painter->fillRect(bg, QColor(255, 255, 255, alpha));

    QPoint mousePosition = QCursor::pos();
    QRect deviceGeo = mContainer->geometry();

    // Get the (x,y) and (height x width) of the box.
    int boxX, boxW;
    if (mResizeCorner == 0 || mResizeCorner == 3) {  // Dragging the left
        boxW = deviceGeo.width() - (mousePosition.x() - deviceGeo.x()) -
               mEmulatorWindow->getRightTransparency();
    } else {  // Dragging the right
        boxW = mousePosition.x() - deviceGeo.x() -
               mEmulatorWindow->getLeftTransparency();
    }
    if (boxW < 256)
        boxW = 256;

    int boxY, boxH;
    if (mResizeCorner == 0 || mResizeCorner == 1) {  // Dragging the top
        boxH = deviceGeo.height() - (mousePosition.y() - deviceGeo.y()) -
               mEmulatorWindow->getBottomTransparency();
    } else {  // Dragging the bottom
        boxH = mousePosition.y() - deviceGeo.y() -
               mEmulatorWindow->getTopTransparency();
    }
    if (boxH < 256)
        boxH = 256;

    // Get the container size
    int containerW = deviceGeo.width() -
                     mEmulatorWindow->getLeftTransparency() -
                     mEmulatorWindow->getRightTransparency();
    int containerH = deviceGeo.height() -
                     mEmulatorWindow->getTopTransparency() -
                     mEmulatorWindow->getBottomTransparency();

    // Adjust the box size to match the container's aspect ratio
    QSize boxSize(containerW, containerH);
    boxSize.scale(boxW, boxH, Qt::KeepAspectRatio);
    boxW = boxSize.width();
    boxH = boxSize.height();

    // Compute the box location using this adjusted size
    if (mResizeCorner == 0 || mResizeCorner == 3) {  // Dragging the left
        boxX = deviceGeo.x() + deviceGeo.width() -
               mEmulatorWindow->getRightTransparency() - boxW;
    } else {  // Dragging the right
        boxX = deviceGeo.x() + mEmulatorWindow->getLeftTransparency();
    }
    if (mResizeCorner == 0 || mResizeCorner == 1) {  // Dragging the top
        boxY = deviceGeo.y() + deviceGeo.height() -
               mEmulatorWindow->getBottomTransparency() - boxH;
    } else {  // Dragging the bottom
        boxY = deviceGeo.y() + mEmulatorWindow->getTopTransparency();
    }

    // Need to subtract off the screen origin
    boxX -= x();
    boxY -= y();

    // Fill the entire rectangle with a see-through color
    painter->fillRect(boxX, boxY, boxW, boxH, QBrush(QColor(RESIZE_RGB, 64)));

    // Outline the rectangle with the same color, but opaque
    QPen pen = painter->pen();
    pen.setWidth(2);
    pen.setColor(QColor(RESIZE_RGB, 255));
    pen.setStyle(Qt::SolidLine);
    painter->setPen(pen);
    painter->drawRect(boxX, boxY, boxW, boxH);
}

void PicoEmulatorOverlay::paintForResize(int mouseX, int mouseY) {
    mMode = OverlayMode::Resize;
    // Trigger a paint event
    repaint();
}

void PicoEmulatorOverlay::hide() {
    QFrame::hide();
    setMouseTracking(false);

    if (mMode == OverlayMode::Resize) {
        // Resize mode enlarged the overlay. Put it back to
        // the container size.
        setGeometry(mContainer->geometry());
        mContainer->activateWindow();
    }

    mMode = OverlayMode::Hidden;

    if (mReleaseOnClose) {
        mEmulatorWindow->handleMouseEvent(kEventMouseButtonUp, kMouseButtonLeft,
                                          mPrimaryTouchPoint, QPoint(0, 0));

        mEmulatorWindow->handleMouseEvent(kEventMouseButtonUp,
                                          kMouseButtonSecondaryTouch,
                                          mSecondaryTouchPoint, QPoint(0, 0));
        mReleaseOnClose = false;
    }
}

void PicoEmulatorOverlay::slot_animationValueChanged(const QVariant& value) {
    mLerpValue = value.toDouble() / mTouchPointAnimation.endValue().toDouble();
    repaint();
}

void PicoEmulatorOverlay::hideAndFocusContainer() {
    hide();
    mContainer->setFocus();
    mContainer->activateWindow();
}

void PicoEmulatorOverlay::updateTouchPoints(QMouseEvent* event) {
    mPrimaryTouchPoint = primaryPinchPoint();
    mSecondaryTouchPoint = secondaryPinchPoint();
}

QPoint PicoEmulatorOverlay::primaryPinchPoint() const {
    return mLastMousePos;
}

QPoint PicoEmulatorOverlay::secondaryPinchPoint() const {
    return mLastMousePos + 2 * (mTwoHandedCenter - mLastMousePos);
}

bool PicoEmulatorOverlay::isVisible() const {
    return mMode != OverlayMode::Hidden;
}
