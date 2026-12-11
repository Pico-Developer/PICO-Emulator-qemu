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

#include "android/console.h"
#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/tool-window.h"
#include "host-common/hw-config-helper.h"
#include "host-common/hw-config.h"

#include <QBrush>
#include <QColor>
#include <QCursor>
#include <QLineF>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QRadialGradient>
#include <QWindow>

namespace {
// Geometry
constexpr int kInitialTwoHandedMouseOffsetX = 100;
constexpr int kInitialTwoHandedMouseOffsetY = 0;
constexpr int kTwoHandedCenterInnerRadiusPx = 7;
constexpr int kTwoHandedTouchRadiusPx = 17;
constexpr int kTwoHandedTouchLineGapPx = 4;
constexpr int kTouchOutlineWidthPx = 2;
constexpr int kTouchOuterStrokeExtraWidthPx = 1;

// Line
constexpr int kCenterDashWidthPx = 2;

// Color
const QColor kResizeColor(0x01, 0xBE, 0xA4);
const QColor kAccentColor(0x00, 0xBE, 0xA4);
const QColor kAccentBorderColor(0x00, 0x68, 0x5F);
const QColor kTouchFillCenterColor(178, 186, 184, 110);
const QColor kTouchFillMidColor(158, 178, 172, 100);
const QColor kTouchFillEdgeColor(92, 156, 146, 90);
const QColor kTouchOuterStrokeColor(255, 255, 255, 125);
const QColor kTouchInnerStrokeColor(0x00, 0x3B, 0x36, 255);
const QColor kCenterDashColor(228, 228, 228, 175);
const QColor kResizeFillColor(kResizeColor.red(),
                              kResizeColor.green(),
                              kResizeColor.blue(),
                              64);
const QColor kResizeOutlineColor(kResizeColor.red(),
                                 kResizeColor.green(),
                                 kResizeColor.blue(),
                                 255);

class PainterState {
public:
    explicit PainterState(QPainter* painter) : painter_(painter) {
        if (painter_) {
            painter_->save();
        }
    }
    PainterState(const PainterState&) = delete;
    PainterState& operator=(const PainterState&) = delete;
    PainterState(PainterState&&) = delete;
    PainterState& operator=(PainterState&&) = delete;
    ~PainterState() {
        if (painter_) {
            painter_->restore();
        }
    }

private:
    QPainter* painter_ = nullptr;
};

QRectF circleRect(const QPoint& center, int radius) {
    return QRectF(center.x() - radius, center.y() - radius, 2.0 * radius,
                  2.0 * radius);
}

void drawTouchMarker(QPainter* painter, const QPoint& center, int radius) {
    if (!painter || radius <= 0) {
        return;
    }

    const QRectF rect = circleRect(center, radius);
    PainterState state(painter);
    painter->setPen(Qt::NoPen);

    QRadialGradient fill(rect.center(), radius);
    fill.setFocalPoint(rect.center());
    fill.setColorAt(0.00, kTouchFillCenterColor);
    fill.setColorAt(0.65, kTouchFillMidColor);
    fill.setColorAt(1.00, kTouchFillEdgeColor);
    painter->setBrush(fill);
    painter->drawEllipse(rect);

    QPen outerStroke(kTouchOuterStrokeColor);
    const int outerStrokeWidth =
            kTouchOutlineWidthPx + kTouchOuterStrokeExtraWidthPx;
    outerStroke.setWidth(outerStrokeWidth);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(outerStroke);
    const qreal outerInset = outerStrokeWidth / 2.0;
    const QRectF outerRect =
            rect.adjusted(-outerInset, -outerInset, outerInset, outerInset);
    painter->drawEllipse(outerRect);

    QPen innerStroke(kTouchInnerStrokeColor);
    innerStroke.setWidth(kTouchOutlineWidthPx);
    painter->setPen(innerStroke);
    painter->drawEllipse(rect);
}

void drawCenterDashRing(QPainter* painter,
                        const QPoint& center,
                        int outer_radius) {
    if (!painter || outer_radius <= 0) {
        return;
    }

    PainterState state(painter);
    const QRectF outerRect(center.x() - outer_radius, center.y() - outer_radius,
                           2.0 * outer_radius, 2.0 * outer_radius);

    QPen dashPen(kCenterDashColor);
    dashPen.setWidth(kCenterDashWidthPx);
    dashPen.setCapStyle(Qt::RoundCap);
    dashPen.setDashPattern({1.0, 2.0});
    painter->setPen(dashPen);
    painter->setBrush(Qt::NoBrush);
    painter->drawEllipse(outerRect);
}

QRect emulatorWindowOverlayGeometry(EmulatorQtWindow* emulatorWindow) {
    if (!emulatorWindow) {
        return {};
    }
    return QRect(emulatorWindow->mapToGlobal(QPoint()), emulatorWindow->size());
}

void forwardMouseEventToEmulator(EmulatorQtWindow* emulatorWindow,
                                 QMouseEvent* event) {
    if (!emulatorWindow || !event) {
        return;
    }

    const QPoint pos = emulatorWindow->mapFromGlobal(event->globalPos());
    if (!emulatorWindow->rect().contains(pos)) {
        return;
    }

#if __APPLE__
    QMouseEvent forwardedEvent(event->type(), pos, event->globalPos(),
                               Qt::LeftButton, Qt::LeftButton,
                               event->modifiers());
#else
    QMouseEvent forwardedEvent(event->type(), pos, event->globalPos(),
                               event->button(), event->buttons(),
                               event->modifiers());
#endif

    switch (event->type()) {
        case QEvent::MouseMove:
            emulatorWindow->mouseMoveEvent(&forwardedEvent);
            break;
        case QEvent::MouseButtonPress:
            emulatorWindow->mousePressEvent(&forwardedEvent);
            break;
        case QEvent::MouseButtonRelease:
            emulatorWindow->mouseReleaseEvent(&forwardedEvent);
            break;
        default:
            break;
    }
}

}  // namespace

PicoEmulatorOverlay::PicoEmulatorOverlay(EmulatorQtWindow* emulatorWindow,
                                         EmulatorContainer* container)
    : QFrame(container),
      mEmulatorWindow(emulatorWindow),
      mContainer(container),
      mTwoHandedCenter(-1, -1),
      mPrimaryTouchPoint(-1, -1),
      mSecondaryTouchPoint(-1, -1),
      mReleaseOnClose(false),
      mResizeCorner(0),
      mMode(OverlayMode::Hidden) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::Tool);
    setAttribute(Qt::WA_TranslucentBackground);
    setGeometry(emulatorWindowOverlayGeometry(emulatorWindow));

#ifdef __linux__
    setWindowFlags(windowFlags() | Qt::X11BypassWindowManagerHint);
#endif
}

PicoEmulatorOverlay::~PicoEmulatorOverlay() = default;

void PicoEmulatorOverlay::focusOutEvent(QFocusEvent* event) {
    if (mMode == OverlayMode::TwoHanded) {
        hideAndFocusContainer();
    }
    QFrame::focusOutEvent(event);
}

void PicoEmulatorOverlay::hideEvent(QHideEvent* event) {
    Q_UNUSED(event);
    QFrame::hideEvent(event);
}

void PicoEmulatorOverlay::keyPressEvent(QKeyEvent* event) {
    if (!mEmulatorWindow) {
        return;
    }
    mEmulatorWindow->keyPressEvent(event);
}

void PicoEmulatorOverlay::keyReleaseEvent(QKeyEvent* event) {
    if (!mEmulatorWindow) {
        return;
    }
#if __APPLE__
    const auto hide_key = Qt::Key_Meta;
#else
    const auto hide_key = Qt::Key_Control;
#endif
    if (event->key() == hide_key || event->key() == Qt::Key_Shift) {
        hideAndFocusContainer();
    } else {
        mEmulatorWindow->keyReleaseEvent(event);
    }
}

void PicoEmulatorOverlay::mouseMoveEvent(QMouseEvent* event) {
    if (mMode == OverlayMode::TwoHanded) {
        mLastMousePos = event->pos();
        updateTwoHandedTouchPoints();
        update();
    } else if (mMode == OverlayMode::Resize) {
        update();
    }
    forwardMouseEventToEmulator(mEmulatorWindow, event);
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
    forwardMouseEventToEmulator(mEmulatorWindow, event);
}

void PicoEmulatorOverlay::mouseReleaseEvent(QMouseEvent* event) {
    forwardMouseEventToEmulator(mEmulatorWindow, event);
}

void PicoEmulatorOverlay::moveEvent(QMoveEvent* event) {
    if (mMode == OverlayMode::TwoHanded || mMode == OverlayMode::Resize) {
        hideAndFocusContainer();
    }
    QFrame::moveEvent(event);
}

void PicoEmulatorOverlay::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    constexpr int kBaseOverlayAlpha = 0;
    int alpha = kBaseOverlayAlpha;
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
        drawResizeBox(&painter, alpha);
        return;
    }

    QRect bg(QPoint(0, 0), size());
    painter.fillRect(bg, QColor(255, 255, 255, alpha));

    if (mMode == OverlayMode::TwoHanded) {
        drawTwoHandedGesture(&painter);
    }
}

void PicoEmulatorOverlay::showEvent(QShowEvent* event) {
    setFocus();
    activateWindow();
    QFrame::showEvent(event);
}

void PicoEmulatorOverlay::showForTwoHanded(bool centerTouches,
                                           QPoint centerPosition) {
    if (!mEmulatorWindow) {
        return;
    }
    if (mMode != OverlayMode::Hidden) {
        dwarning("%s: %d, mMode: %d != OverlayMode::Hidden", __func__, __LINE__,
                 mMode);
        return;
    }

    setGeometry(emulatorWindowOverlayGeometry(mEmulatorWindow));

    if (!geometry().contains(QCursor::pos())) {
        return;
    }

    QPoint mousePosition = mapFromGlobal(QCursor::pos());
    mTwoHandedCenter = centerTouches ? centerPosition : mousePosition;
    const bool mousePositionMode = !centerTouches;
    mTwoHandedCenterIsMousePosition = mousePositionMode;
    if (mousePositionMode) {
        const QPoint initialOffset(kInitialTwoHandedMouseOffsetX,
                                   kInitialTwoHandedMouseOffsetY);
        mousePosition = mTwoHandedCenter + initialOffset;
        QCursor::setPos(mapToGlobal(mousePosition));
    }

    // Show and render the frame once before the mode is changed.
    // This ensures that the first frame of the overlay that is rendered *does
    // not* show the center point, as this has adverse effects on OSX (it seems
    // to corrupt the alpha portion of the color buffer, leaving the original
    // location of the point with a different alpha, resulting in a shadow).
    show();
    update();

    mMode = OverlayMode::TwoHanded;
    setCursor(Qt::ArrowCursor);
    setMouseTracking(true);
    grabMouse();

    mLastMousePos = mousePosition;
    updateTwoHandedTouchPoints();
    update();
}

void PicoEmulatorOverlay::showForResize(int whichCorner) {
    if (!mEmulatorWindow) {
        return;
    }
    QRect screenGeo;
    const auto* screen = window() && window()->windowHandle()
                                 ? window()->windowHandle()->screen()
                                 : nullptr;
    if (!screen) {
        return;
    }
    screenGeo = screen->geometry();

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
}

void PicoEmulatorOverlay::paintForResize(int mouseX, int mouseY) {
    Q_UNUSED(mouseX);
    Q_UNUSED(mouseY);
    mMode = OverlayMode::Resize;
    repaint();
}

bool PicoEmulatorOverlay::isVisible() const {
    return mMode != OverlayMode::Hidden;
}

void PicoEmulatorOverlay::hide() {
    if (!mEmulatorWindow || !mContainer) {
        QFrame::hide();
        setMouseTracking(false);
        releaseMouse();
        mMode = OverlayMode::Hidden;
        mTwoHandedCenterIsMousePosition = false;
        mReleaseOnClose = false;
        return;
    }
    if (mMode == OverlayMode::TwoHanded && mTwoHandedCenterIsMousePosition) {
        QCursor::setPos(mapToGlobal(mTwoHandedCenter));
    }
    QFrame::hide();
    setMouseTracking(false);
    releaseMouse();

    if (mMode == OverlayMode::Resize) {
        setGeometry(emulatorWindowOverlayGeometry(mEmulatorWindow));
        mContainer->activateWindow();
    }

    mMode = OverlayMode::Hidden;
    mTwoHandedCenterIsMousePosition = false;

    if (mReleaseOnClose) {
        mEmulatorWindow->handleMouseEvent(kEventMouseButtonUp, kMouseButtonLeft,
                                          mPrimaryTouchPoint, QPoint(0, 0));
        mEmulatorWindow->handleMouseEvent(kEventMouseButtonUp,
                                          kMouseButtonSecondaryTouch,
                                          mSecondaryTouchPoint, QPoint(0, 0));
        mReleaseOnClose = false;
    }
}

void PicoEmulatorOverlay::hideAndFocusContainer() {
    if (!mContainer) {
        hide();
        return;
    }
    hide();
    mContainer->setFocus();
    mContainer->activateWindow();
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
    const int left_transparency = mEmulatorWindow->getLeftTransparency();
    const int right_transparency = mEmulatorWindow->getRightTransparency();
    const int top_transparency = mEmulatorWindow->getTopTransparency();
    const int bottom_transparency = mEmulatorWindow->getBottomTransparency();
    const int containerW =
            deviceGeo.width() - left_transparency - right_transparency;
    const int containerH =
            deviceGeo.height() - top_transparency - bottom_transparency;

    // Adjust the box size to match the container's aspect ratio
    QSize boxSize(containerW, containerH);
    boxSize.scale(boxW, boxH, Qt::KeepAspectRatio);
    boxW = boxSize.width();
    boxH = boxSize.height();

    // Compute the box location using this adjusted size
    if (mResizeCorner == 0 || mResizeCorner == 3) {  // Dragging the left
        boxX = deviceGeo.x() + deviceGeo.width() - right_transparency - boxW;
    } else {  // Dragging the right
        boxX = deviceGeo.x() + left_transparency;
    }
    if (mResizeCorner == 0 || mResizeCorner == 1) {  // Dragging the top
        boxY = deviceGeo.y() + deviceGeo.height() - bottom_transparency - boxH;
    } else {  // Dragging the bottom
        boxY = deviceGeo.y() + top_transparency;
    }

    // Need to subtract off the screen origin
    boxX -= x();
    boxY -= y();

    // Fill the entire rectangle with a see-through color
    painter->fillRect(boxX, boxY, boxW, boxH, QBrush(kResizeFillColor));

    // Outline the rectangle with the same color, but opaque
    QPen pen = painter->pen();
    pen.setWidth(2);
    pen.setColor(kResizeOutlineColor);
    pen.setStyle(Qt::SolidLine);
    painter->setPen(pen);
    painter->drawRect(boxX, boxY, boxW, boxH);
}

void PicoEmulatorOverlay::drawTwoHandedGesture(QPainter* painter) {
    if (!painter) {
        return;
    }

    const double lerpValue = 1.0;
    const QPoint primaryPoint = primaryTouchPoint();
    const QPoint secondaryPoint = secondaryTouchPoint();

    painter->save();
    painter->setOpacity(lerpValue);
    drawTouchMarker(painter, primaryPoint, kTwoHandedTouchRadiusPx);
    drawTouchMarker(painter, secondaryPoint, kTwoHandedTouchRadiusPx);
    drawCenterDashRing(painter, mTwoHandedCenter, kTwoHandedTouchRadiusPx);
    drawTouchMarker(painter, mTwoHandedCenter, kTwoHandedCenterInnerRadiusPx);
    painter->restore();

    painter->save();
    painter->setOpacity(.67 * lerpValue);
    painter->setPen(QPen(kAccentColor));

    const qreal lineInset = kTwoHandedTouchRadiusPx + kTwoHandedTouchLineGapPx;

    QLineF lineToOne(QPointF(), primaryPoint - mTwoHandedCenter);
    if (lineToOne.length() > 2.0 * lineInset) {
        QPointF delta = (lineToOne.unitVector().p2() * lineInset);
        painter->drawLine(
                QLineF(mTwoHandedCenter + delta, primaryPoint - delta));
    }

    QLineF lineToTwo(QPointF(), secondaryPoint - mTwoHandedCenter);
    if (lineToTwo.length() > 2.0 * lineInset) {
        QPointF delta = (lineToTwo.unitVector().p2() * lineInset);
        painter->drawLine(
                QLineF(mTwoHandedCenter + delta, secondaryPoint - delta));
    }

    painter->restore();
}

void PicoEmulatorOverlay::updateTwoHandedTouchPoints() {
    mPrimaryTouchPoint = primaryTouchPoint();
    mSecondaryTouchPoint = secondaryTouchPoint();
}

QPoint PicoEmulatorOverlay::primaryTouchPoint() const {
    return mLastMousePos;
}

QPoint PicoEmulatorOverlay::secondaryTouchPoint() const {
    return mLastMousePos + 2 * (mTwoHandedCenter - mLastMousePos);
}
