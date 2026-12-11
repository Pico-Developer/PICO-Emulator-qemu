/*
 * Copyright (c) 2026 ByteDance Ltd.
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

#include "android/skin/qt/recording-crop-overlay.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QShowEvent>

#ifdef __APPLE__
#include "android/skin/qt/mac-native-window.h"
#endif

namespace {

constexpr int kAspectWidth = 16;
constexpr int kAspectHeight = 9;
constexpr int kMaskAlpha = 145;
constexpr int kBorderAlpha = 90;

QRectF CenteredCropRect(const QRectF& bounds) {
    if (bounds.isEmpty()) {
        return {};
    }

    qreal width = bounds.width();
    qreal height = width * kAspectHeight / kAspectWidth;
    if (height > bounds.height()) {
        height = bounds.height();
        width = height * kAspectWidth / kAspectHeight;
    }

    QRectF crop(0.0, 0.0, width, height);
    crop.moveCenter(bounds.center());
    return crop;
}

}  // namespace

RecordingCropOverlay::RecordingCropOverlay(QWidget* parent) : QWidget(parent) {
#ifdef __APPLE__
    Qt::WindowFlags baseFlag = Qt::Dialog;
#else
    Qt::WindowFlags baseFlag = Qt::Tool;
#endif
    setWindowFlags(baseFlag | Qt::FramelessWindowHint |
                   Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus |
                   Qt::WindowTransparentForInput);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
}

void RecordingCropOverlay::showForDisplay(const QRect& displayRect,
                                          const QRect& visibleRect) {
    const QRect overlayRect = displayRect.intersected(visibleRect);
    if (!overlayRect.isValid()) {
        hide();
        return;
    }

    // Derive the crop from the full display, then translate it into the
    // clipped overlay's local coordinates so clipping never recenters it.
    mCropRect = CenteredCropRect(displayRect)
                        .translated(-QPointF(overlayRect.topLeft()));
    if (geometry() != overlayRect) {
        setGeometry(overlayRect);
    }
    update();
    if (!isVisible()) {
        show();
    }
}

void RecordingCropOverlay::paintEvent(QPaintEvent*) {
    const QRectF bounds(rect());
    if (mCropRect.isEmpty()) {
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    QPainterPath mask;
    mask.setFillRule(Qt::OddEvenFill);
    mask.addRect(bounds);
    mask.addRect(mCropRect);
    painter.fillPath(mask, QColor(0, 0, 0, kMaskAlpha));

    QPen border(QColor(255, 255, 255, kBorderAlpha));
    border.setWidthF(1.0);
    painter.setPen(border);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(mCropRect.adjusted(0.5, 0.5, -0.5, -0.5));
}

void RecordingCropOverlay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);

#ifdef __APPLE__
    QWidget* parent = parentWidget();
    if (!parent) {
        return;
    }

    void* parentWindow = getNSWindow((void*)parent->effectiveWinId());
    void* overlayWindow = getNSWindow((void*)effectiveWinId());
    if (parentWindow && overlayWindow && parentWindow != overlayWindow) {
        nsWindowAdopt(parentWindow, overlayWindow);
    }
#endif
}
