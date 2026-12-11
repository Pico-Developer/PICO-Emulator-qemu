/*
 * Copyright (c) 2025 ByteDance Ltd.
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

#include "circle-tick-slider.h"

#include <QMouseEvent>
#include <QPainter>
#include <QStyleOptionSlider>
#include <QtGlobal>
#include <limits>

// Helper: snap value onto [min, max] tick grid with given step.
// Robust against overflow via 64-bit math and clamps within [min, max].
static int snapToTickGrid(int value, int min, int max, int step) {
    if (step <= 0 || max <= min) {
        return value;
    }

    const qint64 min64 = static_cast<qint64>(min);
    const qint64 max64 = static_cast<qint64>(max);
    const qint64 value64 = static_cast<qint64>(value);
    const qint64 step64 = static_cast<qint64>(step);

    const qint64 delta = value64 - min64;
    const qint64 snappedDelta = ((delta + step64 / 2) / step64) * step64;
    qint64 snappedValue64 = min64 + snappedDelta;
    snappedValue64 = qBound(min64, snappedValue64, max64);

    return static_cast<int>(snappedValue64);
}

CircleTickSlider::CircleTickSlider(QWidget* parent)
    : QSlider(Qt::Horizontal, parent) {
    setMouseTracking(true);
}

// ----- configuration setters -------------------------------------------------

void CircleTickSlider::setTickRadius(int radius) {
    mTickRadius = radius;
    update();
}

void CircleTickSlider::setHoverTickRadius(int radius) {
    mHoverTickRadius = radius;
    update();
}

void CircleTickSlider::setTickColor(const QColor& color) {
    mTickColor = color;
    update();
}

void CircleTickSlider::setHoverTickColor(const QColor& color) {
    mHoverTickColor = color;
    update();
}

void CircleTickSlider::setHoverIncludesCurrentTick(bool enabled) {
    mHoverIncludesCurrentTick = enabled;
    update();
}

void CircleTickSlider::setClickToJumpEnabled(bool enabled) {
    mClickToJumpEnabled = enabled;
}

// ----- tick helpers ----------------------------------------------------------

int CircleTickSlider::tickStep() const {
    const int interval = tickInterval();
    if (interval > 0) {
        return interval;
    }
    return singleStep() > 0 ? singleStep() : 0;
}

bool CircleTickSlider::computeTickRange(int& sliderMin,
                                        int& sliderMax,
                                        int& step) const {
    sliderMin = minimum();
    sliderMax = maximum();
    step = tickStep();

    if (sliderMax <= sliderMin || step <= 0) {
        return false;
    }
    return true;
}

int CircleTickSlider::tickCount() const {
    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step)) {
        return 0;
    }
    return (sliderMax - sliderMin) / step + 1;
}

int CircleTickSlider::tickIndexForValueInternal(int value,
                                                int sliderMin,
                                                int step) const {
    if (step <= 0) {
        return -1;
    }
    const int delta = value - sliderMin;
    if (delta < 0 || delta % step != 0) {
        return -1;
    }
    return delta / step;
}

int CircleTickSlider::tickIndexForValue(int value) const {
    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step)) {
        return -1;
    }
    if (value < sliderMin || value > sliderMax) {
        return -1;
    }

    const int index = tickIndexForValueInternal(value, sliderMin, step);
    if (index < 0 || sliderMin + index * step > sliderMax) {
        return -1;
    }
    return index;
}

int CircleTickSlider::tickValueForIndex(int index) const {
    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step)) {
        return 0;
    }
    if (index < 0) {
        return 0;
    }

    const int value = sliderMin + index * step;
    if (value < sliderMin || value > sliderMax) {
        return 0;
    }
    return value;
}

QPoint CircleTickSlider::tickCenterLocalForValue(int value) const {
    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step)) {
        return {};
    }
    if (value < sliderMin || value > sliderMax) {
        return {};
    }

    QStyleOptionSlider baseOption;
    initStyleOption(&baseOption);
    return tickCenterForValue(baseOption, value);
}

QPoint CircleTickSlider::tickCenterGlobalForValue(int value) const {
    return mapToGlobal(tickCenterLocalForValue(value));
}

QRect CircleTickSlider::tickRectLocalForValue(int value,
                                              bool hoverStyle) const {
    const QPoint center = tickCenterLocalForValue(value);
    if (center.isNull()) {
        return {};
    }

    const int radius = hoverStyle ? mHoverTickRadius : mTickRadius;
    return QRect(center.x() - radius, center.y() - radius, radius * 2,
                 radius * 2);
}

// ----- geometry utilities ----------------------------------------------------

// Uses style geometry (subControlRect) so ticks stay aligned
// with the handle and groove for the current QStyle.
QPoint CircleTickSlider::tickCenterForValue(
        const QStyleOptionSlider& baseOption,
        int sliderValue) const {
    QStyleOptionSlider option = baseOption;
    option.sliderPosition = sliderValue;
    option.sliderValue = sliderValue;

    const QRect handleRect = style()->subControlRect(
            QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);

    const QRect grooveRect = style()->subControlRect(
            QStyle::CC_Slider, &baseOption, QStyle::SC_SliderGroove, this);

    const int centerX = handleRect.center().x();
    const int grooveCenterY = grooveRect.center().y();
    const int centerY = grooveCenterY;

    // Small tweak to better match typical style rendering.
    return QPoint(centerX + 1, centerY + 1);
}

// Simple O(tickCount) hit-test: sufficient for typical sliders.
int CircleTickSlider::hitTestTickAt(
        const QPoint& position,
        const QStyleOptionSlider& baseOption) const {
    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step)) {
        return -1;
    }

    int matchedValue = -1;
    int bestDistanceSquared = std::numeric_limits<int>::max();

    for (int value = sliderMin; value <= sliderMax; value += step) {
        if (!mHoverIncludesCurrentTick && value == this->value()) {
            continue;
        }

        const QPoint tickCenter = tickCenterForValue(baseOption, value);
        const int dx = position.x() - tickCenter.x();
        const int dy = position.y() - tickCenter.y();
        const int distanceSquared = dx * dx + dy * dy;

        const int hitRadius = mHoverTickRadius + 2;
        if (distanceSquared <= hitRadius * hitRadius &&
            distanceSquared < bestDistanceSquared) {
            bestDistanceSquared = distanceSquared;
            matchedValue = value;
        }
    }

    return matchedValue;
}

// ----- event handlers --------------------------------------------------------

void CircleTickSlider::paintEvent(QPaintEvent* event) {
    QSlider::paintEvent(event);

    QStyleOptionSlider baseOption;
    initStyleOption(&baseOption);

    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step)) {
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);

    for (int value = sliderMin; value <= sliderMax; value += step) {
        const QPoint center = tickCenterForValue(baseOption, value);

        const bool isHovered = (value == mHoverValue);
        const bool isCurrent = (value == this->value());

        int radius = mTickRadius;
        QColor color = mTickColor;

        if (isHovered && (!isCurrent || mHoverIncludesCurrentTick)) {
            radius = mHoverTickRadius;
            color = mHoverTickColor;
        }

        painter.setBrush(color);
        painter.drawEllipse(center, radius, radius);
    }
}

void CircleTickSlider::mouseMoveEvent(QMouseEvent* event) {
    QSlider::mouseMoveEvent(event);

    QStyleOptionSlider baseOption;
    initStyleOption(&baseOption);

    const int newHoverValue = hitTestTickAt(event->pos(), baseOption);
    if (newHoverValue == mHoverValue) {
        return;
    }

    mHoverValue = newHoverValue;
    update();

    if (mHoverValue != -1) {
        const QPoint localCenter = tickCenterForValue(baseOption, mHoverValue);
        const QPoint globalCenter = mapToGlobal(localCenter);

        int sliderMin = 0;
        int sliderMax = 0;
        int step = 0;
        if (!computeTickRange(sliderMin, sliderMax, step)) {
            emit tickHoverChanged(false, 0, -1, QPoint());
            return;
        }

        const int index =
                tickIndexForValueInternal(mHoverValue, sliderMin, step);
        emit tickHoverChanged(true, mHoverValue, index, globalCenter);
    } else {
        emit tickHoverChanged(false, 0, -1, QPoint());
    }
}

void CircleTickSlider::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && mClickToJumpEnabled) {
        QStyleOptionSlider option;
        initStyleOption(&option);

        // If click is on the handle, preserve default drag behaviour.
        const QRect handleRect = style()->subControlRect(
                QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
        if (handleRect.contains(event->pos())) {
            QSlider::mousePressEvent(event);
            return;
        }

        const QRect grooveRect = style()->subControlRect(
                QStyle::CC_Slider, &option, QStyle::SC_SliderGroove, this);

        int sliderMin = 0;
        int sliderMax = 0;
        int step = 0;
        if (!computeTickRange(sliderMin, sliderMax, step) ||
            grooveRect.width() <= 0) {
            QSlider::mousePressEvent(event);
            return;
        }

        const int clampedX =
                qBound(grooveRect.left(), event->pos().x(), grooveRect.right());
        const int positionInGroove = clampedX - grooveRect.left();

        int sliderValue = QStyle::sliderValueFromPosition(
                sliderMin, sliderMax, positionInGroove, grooveRect.width(),
                /*upsideDown=*/false);

        sliderValue = snapToTickGrid(sliderValue, sliderMin, sliderMax, step);

        setValue(sliderValue);

        const int index =
                tickIndexForValueInternal(sliderValue, sliderMin, step);
        const QPoint localCenter = tickCenterForValue(option, sliderValue);
        const QPoint globalCenter = mapToGlobal(localCenter);

        emit tickClicked(sliderValue, index, globalCenter);

        event->accept();
        return;
    }

    QSlider::mousePressEvent(event);
}

void CircleTickSlider::mouseReleaseEvent(QMouseEvent* event) {
    // Let QSlider finish the drag and update value().
    QSlider::mouseReleaseEvent(event);

    int sliderMin = 0;
    int sliderMax = 0;
    int step = 0;
    if (!computeTickRange(sliderMin, sliderMax, step) || step <= 0) {
        return;
    }

    int v = value();
    if (v < sliderMin || v > sliderMax) {
        return;
    }

    const int snapped = snapToTickGrid(v, sliderMin, sliderMax, step);
    if (snapped != v) {
        setValue(snapped);
    }
}

void CircleTickSlider::leaveEvent(QEvent* event) {
    QSlider::leaveEvent(event);

    if (mHoverValue != -1) {
        mHoverValue = -1;
        update();
    }
    emit tickHoverChanged(false, 0, -1, QPoint());
}
