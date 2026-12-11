// Copyright (C) 2017 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "android/skin/qt/video-player/VideoPlayerWidget.h"

#include <QImage>        // for QImage
#include <QPaintDevice>  // for QPaintDevice
#include <QPainter>      // for QPainter
#include <QRect>         // for QRect

class QPaintEvent;
class QWidget;

namespace android {
namespace videoplayer {

VideoPlayerWidget::VideoPlayerWidget(QWidget* parent)
    : QWidget(parent), mBuffer(nullptr), mBufferLen(0) {}

VideoPlayerWidget::~VideoPlayerWidget() {}

void VideoPlayerWidget::getRenderTargetSize(
        float sampleAspectRatio,
        int video_width,
        int video_height,
        int* resultRenderTargetWidth,
        int* resultRenderTargetHeight) {
    const qreal dpr = devicePixelRatioF();

    int maxHeight = static_cast<int>(height() * dpr);
    int maxWidth = static_cast<int>(width() * dpr);
    if (maxHeight <= 0)
        maxHeight = 1;
    if (maxWidth <= 0)
        maxWidth = 1;

    int targetHeight = maxHeight;
    int targetWidth = ((int)(targetHeight * sampleAspectRatio)) & -3;
    if (targetWidth > maxWidth) {
        targetWidth = maxWidth;
        targetHeight = ((int)(targetWidth / sampleAspectRatio)) & -3;
    }

    *resultRenderTargetWidth = targetWidth;
    *resultRenderTargetHeight = targetHeight;
}

void VideoPlayerWidget::paintEvent(QPaintEvent* e) {
    QPainter painter(this);

    if (mBuffer == nullptr || mBufferLen <= 0) {
        return;
    }

    QImage frameImage = QImage::fromData(mBuffer, mBufferLen, "PPM");
    if (frameImage.isNull()) {
        return;
    }

    // HiDPI: tag the frame with widget DPR to avoid extra scaling blur.
    frameImage.setDevicePixelRatio(devicePixelRatioF());

    const QRectF widgetRect(rect());
    QRectF frameRectInWidget(
            QPointF(0.0, 0.0),
            frameImage.size() / frameImage.devicePixelRatioF());
    frameRectInWidget.moveCenter(widgetRect.center());

    painter.drawImage(frameRectInWidget.topLeft(), frameImage);
}

}  // namespace videoplayer
}  // namespace android
