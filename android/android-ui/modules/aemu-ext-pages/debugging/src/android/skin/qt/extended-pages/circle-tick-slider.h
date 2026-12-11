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

#pragma once

#include <QColor>
#include <QPoint>
#include <QRect>
#include <QSlider>

// CircleTickSlider
// ----------------
// QSlider subclass that:
// - draws discrete circular ticks along the groove
// - supports hover visual state for ticks
// - snaps to nearest tick on groove click and on mouse release
// - emits hover/click events for ticks (value, index, position)
class CircleTickSlider : public QSlider {
    Q_OBJECT

    // Exposed to style sheets via qproperty-*.
    Q_PROPERTY(int tickRadius READ tickRadius WRITE setTickRadius)
    Q_PROPERTY(
            int hoverTickRadius READ hoverTickRadius WRITE setHoverTickRadius)
    Q_PROPERTY(QColor tickColor READ tickColor WRITE setTickColor)
    Q_PROPERTY(
            QColor hoverTickColor READ hoverTickColor WRITE setHoverTickColor)
    Q_PROPERTY(bool hoverIncludesCurrentTick READ hoverIncludesCurrentTick WRITE
                       setHoverIncludesCurrentTick)
    Q_PROPERTY(bool clickToJumpEnabled READ clickToJumpEnabled WRITE
                       setClickToJumpEnabled)

public:
    explicit CircleTickSlider(QWidget* parent = nullptr);

    // --- visual config ---

    int tickRadius() const { return mTickRadius; }
    void setTickRadius(int radius);

    int hoverTickRadius() const { return mHoverTickRadius; }
    void setHoverTickRadius(int radius);

    QColor tickColor() const { return mTickColor; }
    void setTickColor(const QColor& color);

    QColor hoverTickColor() const { return mHoverTickColor; }
    void setHoverTickColor(const QColor& color);

    // If false, the current handle tick is excluded from hover hit-testing.
    bool hoverIncludesCurrentTick() const { return mHoverIncludesCurrentTick; }
    void setHoverIncludesCurrentTick(bool enabled);

    // If true, clicking the groove snaps directly to the nearest tick.
    bool clickToJumpEnabled() const { return mClickToJumpEnabled; }
    void setClickToJumpEnabled(bool enabled);

    // --- tick helpers ---

    int tickStep() const;   // derived from tickInterval()/singleStep()
    int tickCount() const;  // number of ticks in [minimum, maximum]

    int tickIndexForValue(int value) const;  // -1 if not on tick grid
    int tickValueForIndex(int index) const;  // 0 if invalid

    QPoint tickCenterLocalForValue(int value) const;  // (0,0) if invalid
    QPoint tickCenterGlobalForValue(int value) const;

    // Convenience: local rect of tick circle. If hoverStyle == true,
    // uses hoverTickRadius(), otherwise tickRadius().
    QRect tickRectLocalForValue(int value, bool hoverStyle = true) const;

signals:
    // Emitted when hovered tick changes.
    // hasTick == true: value/index/globalCenter correspond to current hovered
    // tick. hasTick == false: mouse left all ticks; other fields are undefined.
    void tickHoverChanged(bool hasTick,
                          int value,
                          int index,
                          const QPoint& globalCenter);

    // Emitted when user clicks groove and the slider snaps to a tick.
    void tickClicked(int value, int index, const QPoint& globalCenter);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    // Computes min/max/step for tick grid.
    bool computeTickRange(int& sliderMin, int& sliderMax, int& step) const;

    // Visual center of tick for given slider value, aligned with style.
    QPoint tickCenterForValue(const QStyleOptionSlider& baseOption,
                              int sliderValue) const;

    // Hit-test position against all ticks; returns tick value or -1 if none.
    int hitTestTickAt(const QPoint& position,
                      const QStyleOptionSlider& baseOption) const;

    // Computes tick index for value with known min/step; -1 if not on grid.
    int tickIndexForValueInternal(int value, int sliderMin, int step) const;

private:
    int mHoverValue = -1;
    int mTickRadius = 3;
    int mHoverTickRadius = 5;
    QColor mTickColor = QColor(255, 255, 255, 51);
    QColor mHoverTickColor = QColor(255, 255, 255, 180);
    bool mHoverIncludesCurrentTick = false;
    bool mClickToJumpEnabled = true;
};
