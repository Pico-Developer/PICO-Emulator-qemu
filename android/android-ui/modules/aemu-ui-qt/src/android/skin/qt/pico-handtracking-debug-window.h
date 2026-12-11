#pragma once

#include <QCoreApplication>
#include <QDateTime>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <QVector3D>
#include <QWidget>

#include <algorithm>
#include <cmath>

#include "android/skin/qt/handtracking/HandDebugGeometry.h"
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "android/skin/qt/handtracking/HandDataProcessor.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"

constexpr int kDebugDockMinWidthPx = 320;
constexpr int kDebugDockMaxWidthPx = 640;
// Initial offset from the main emulator window edge when the debug dock appears.
constexpr int kDebugDockInitialOffsetPx = 24;
// Bottom-right hot zone size used to start manual dock resizing.
constexpr int kDebugResizeGripHotZonePx = 24;
// Radius for regular MediaPipe landmark points in the preview.
constexpr qreal kDebugPointRadiusPx = 3.0;
// Radius for key landmarks that are more important for accept-area checks.
constexpr qreal kDebugRequiredPointRadiusPx = 4.0;
// Distance to the camera-frame accept boundary that triggers a red edge warning.
constexpr qreal kDebugFrameEdgeWarningDistancePx = 32.0;
// Number of consecutive overlap frames required to enter the overlap state.
constexpr int kDebugOverlapEnterFrames = 6;
// Number of consecutive non-overlap frames required to exit the overlap state.
constexpr int kDebugOverlapExitFrames = 5;
// Hand is too horizontal when its minimum-area rectangle aspect ratio exceeds this threshold.
constexpr double kDebugHandAspectRatioThreshold = 2.5;
// Handedness confidence below this value is reported as an abnormal state.
constexpr float kDebugHandednessConfidenceThreshold = 0.75f;
// Minimum display duration for a transient warning after its latest raw trigger.
constexpr qint64 kDebugWarningMinVisibleMs = 500;
// Debug-only switches for tuning hand-size distance thresholds before release.
constexpr bool kDebugShowHandSquareBounds = false;
constexpr bool kDebugShowHandSquareAreaRatio = false;
constexpr qreal kDebugHandSquareTooCloseAreaRatio = 0.35;
constexpr qreal kDebugHandSquareTooFarAreaRatio = 0.018;
constexpr qreal kDebugDesignWidthPx = 320.0;
constexpr qreal kDebugDesignTitleHeightPx = 32.0;
constexpr qreal kDebugDesignBaseHeightPx = 254.0;
constexpr qreal kDebugCardX = 0.0;
constexpr qreal kDebugCardY = -1.0;
constexpr qreal kDebugCardBaseHeight = 254.0;
constexpr qreal kDebugCardRadius = 7.0;
constexpr qreal kDebugContentTop = 0.0;
constexpr qreal kDebugPreviewBorderX = 16.5;
constexpr qreal kDebugPreviewBorderY = 12.5;
constexpr qreal kDebugPreviewBackBottomPadding = 12.5;
constexpr qreal kDebugStatusTopGap = 36.5;
constexpr qreal kDebugStatusRowGap = 26.0;
constexpr qreal kDebugStatusBottomPadding = 24.0;
constexpr qreal kDebugStatusDotX = 25.0;
constexpr qreal kDebugStatusLabelX = 37.0;
constexpr qreal kDebugStatusValueX = 67.0;
constexpr qreal kDebugStatusLabelMinWidth = 28.0;
constexpr qreal kDebugStatusLabelValueGap = 6.0;
constexpr qreal kDebugStatusValueRightPadding = 23.0;

inline QString handTrackingDebugTr(const char* sourceText) {
    return QCoreApplication::translate("PicoHandCameraDebugWidget",
                                       sourceText);
}

bool isFiniteDebugPoint(const QVector3D& point) {
    return std::isfinite(point.x()) && std::isfinite(point.y());
}

bool isAcceptedDebugPoint(const QVector3D& point) {
    return isFiniteDebugPoint(point) &&
           point.x() >= kMediaPipeAcceptXMin &&
           point.x() <= kMediaPipeAcceptXMax &&
           point.y() >= kMediaPipeAcceptYMin &&
           point.y() <= kMediaPipeAcceptYMax;
}

// Project a MediaPipe normalized point into the debug panel drawing rect.
QPointF projectNormalizedPointToRect(const QVector3D& point,
                                            const QRectF& rect) {
    const qreal acceptWidth =
            std::max<qreal>(0.001, kMediaPipeAcceptXMax - kMediaPipeAcceptXMin);
    const qreal acceptHeight =
            std::max<qreal>(0.001, kMediaPipeAcceptYMax - kMediaPipeAcceptYMin);
    const qreal acceptedX = (point.x() - kMediaPipeAcceptXMin) / acceptWidth;
    const qreal acceptedY = (point.y() - kMediaPipeAcceptYMin) / acceptHeight;
    return QPointF(rect.left() + acceptedX * rect.width(),
                   rect.top() + acceptedY * rect.height());
}

class PicoHandCameraTitleBar : public QWidget {
public:
    explicit PicoHandCameraTitleBar(QWidget* window) : QWidget(window), mWindow(window) {
        setFixedHeight(kDebugDesignTitleHeightPx);
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(QStringLiteral(
                "QWidget { background-color: #232426; "
                "border-top-left-radius: 8px; border-top-right-radius: 8px; "
                "} "
                "QLabel { font-size: 12px; font-weight: 400; color: #ffffff; } "
                "QPushButton { border: none; }"));

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(16, 8, 15, 8);
        layout->setSpacing(4);

        auto* title =
                new QLabel(handTrackingDebugTr("Hand Tracking Debug"), this);
        layout->addWidget(title);
        layout->addStretch();

        auto* closeButton = new QPushButton(this);
        closeButton->setFixedSize(16, 16);
        closeButton->setIcon(QIcon(QStringLiteral(":/pico-dark/ext-window-close")));
        closeButton->setIconSize(QSize(10, 10));
        layout->addWidget(closeButton);
        QObject::connect(closeButton, &QPushButton::clicked, window, [window]() {
            if (window) {
                window->close();
            }
        });
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && mWindow) {
            mDragging = true;
            mDragStartGlobalPos = event->globalPosition().toPoint();
            mDragStartWindowPos = mWindow->pos();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (mDragging && mWindow && (event->buttons() & Qt::LeftButton)) {
            mWindow->move(mDragStartWindowPos +
                          event->globalPosition().toPoint() -
                          mDragStartGlobalPos);
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            mDragging = false;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    QWidget* mWindow = nullptr;
    bool mDragging = false;
    QPoint mDragStartGlobalPos;
    QPoint mDragStartWindowPos;
};

// Camera debug dock content: draws raw MediaPipe normalized landmarks and posture warnings.
class PicoHandCameraDebugWidget : public QWidget {
public:
    explicit PicoHandCameraDebugWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumWidth(kDebugDockMinWidthPx);
        setMaximumWidth(kDebugDockMaxWidthPx);
        setMouseTracking(true);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAutoFillBackground(false);
    }

    // Recommended canvas size. Height follows the preview-frame aspect ratio
    // while preserving the card and shadow margins.
    QSize sizeHint() const override {
        return QSize(static_cast<int>(std::ceil(kDebugDesignWidthPx)),
                     static_cast<int>(std::ceil(
                             debugDesignHeightForWidth(kDebugDesignWidthPx))));
    }

    // Cache current left/right hand points and clear warning state when a hand disappears.
    void setHands(const QVector<QVector3D>& leftPoints,
                  bool leftAlive,
                  const QVector<QVector3D>& rightPoints,
                  bool rightAlive) {
        mLeftPoints = leftAlive ? leftPoints : QVector<QVector3D>();
        mRightPoints = rightAlive ? rightPoints : QVector<QVector3D>();
        mLeftAlive = leftAlive;
        mRightAlive = rightAlive;
        if (!leftAlive) {
            mLeftOverlapState = {};
            mLeftWarningHoldState = {};
        }
        if (!rightAlive) {
            mRightOverlapState = {};
            mRightWarningHoldState = {};
        }
        update();
    }

    // Apply enter/exit frame hysteresis for the "index/thumb overlap" warning.
    void updateOverlapState(const QVector<QVector3D>& points, bool isRight) {
        OverlapState& state = isRight ? mRightOverlapState : mLeftOverlapState;
        if (points.isEmpty()) {
            state = {};
            return;
        }

        const bool rawOverlap = handtracking::IsThumbIndexOverlapped(
                points,
                debugFrameWidth(),
                debugFrameHeight(),
                kDebugHandAspectRatioThreshold);
        if (rawOverlap) {
            ++state.enterFrames;
            state.exitFrames = 0;
            if (!state.active &&
                state.enterFrames >= kDebugOverlapEnterFrames) {
                state.active = true;
            }
        } else {
            ++state.exitFrames;
            state.enterFrames = 0;
            if (state.active &&
                state.exitFrames >= kDebugOverlapExitFrames) {
                state.active = false;
            }
        }
    }

    void setHandednessScore(float score, bool isRight) {
        if (isRight) {
            mRightHandednessScore = score;
        } else {
            mLeftHandednessScore = score;
        }
        update();
    }

    // Cache camera frame size and resize the outer canvas to keep the original margins.
    void setCameraFrameSize(int frameWidth, int frameHeight) {
        const bool frameSizeChanged =
                mFrameWidth != frameWidth || mFrameHeight != frameHeight;
        mFrameWidth = frameWidth;
        mFrameHeight = frameHeight;
        if (frameSizeChanged) {
            updateGeometry();
            resizeDockHeightToContentWidth();
        }
        update();
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

        drawDebugSurface(painter);
        const QRectF previewRect = debugPreviewBorderRect();
        const QRectF frameRect = debugFrameRect(previewRect);
        if (frameRect.isEmpty()) {
            return;
        }

        drawDebugFrame(painter, previewRect);
        drawDebugHands(painter, frameRect);
        drawDebugStatus(painter);
    }

    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        resizeDockHeightToContentWidth();
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton &&
            isInResizeGripHotZone(event->position())) {
            mResizingFromGrip = true;
            mResizeStartGlobalPos = event->globalPosition().toPoint();
            QWidget* debugWindow = window();
            mResizeStartWindowSize =
                    debugWindow ? debugWindow->size() : QSize(width(), height());
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (mResizingFromGrip) {
            QWidget* debugWindow = window();
            if (debugWindow) {
                const QPoint delta =
                        event->globalPosition().toPoint() - mResizeStartGlobalPos;
                const int targetWidth = std::clamp(
                        mResizeStartWindowSize.width() + delta.x(),
                        kDebugDockMinWidthPx, kDebugDockMaxWidthPx);
                const int targetContentHeight = static_cast<int>(
                        std::ceil(debugDesignHeightForWidth(targetWidth)));
                const int targetWindowHeight =
                        debugWindow->height() + targetContentHeight - height();
                mResizingDockHeight = true;
                debugWindow->resize(targetWidth, targetWindowHeight);
                mResizingDockHeight = false;
            }
            event->accept();
            return;
        }

        setCursor(isInResizeGripHotZone(event->position())
                          ? Qt::SizeFDiagCursor
                          : Qt::ArrowCursor);
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && mResizingFromGrip) {
            mResizingFromGrip = false;
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void leaveEvent(QEvent* event) override {
        if (!mResizingFromGrip) {
            unsetCursor();
        }
        QWidget::leaveEvent(event);
    }

private:
    struct OverlapState {
        // Separate enter/exit counters implement simple hysteresis for the overlap warning.
        int enterFrames = 0;
        int exitFrames = 0;
        bool active = false;
    };

    struct HandStatusLine {
        QString text;
        bool warning = false;
        bool inactive = false;
    };

    struct WarningHoldEntry {
        QString text;
        qint64 expireAtMs = 0;
    };

    struct WarningHoldState {
        QVector<WarningHoldEntry> entries;
    };

    struct HandSquareBounds {
        QRectF normalizedRect;
        qreal areaRatio = 0.0;
        bool valid = false;
    };

    int debugFrameWidth() const {
        return mFrameWidth > 0 ? mFrameWidth : HandRuntimeConfig::getSourceW();
    }

    int debugFrameHeight() const {
        return mFrameHeight > 0 ? mFrameHeight : HandRuntimeConfig::getSourceH();
    }

    qreal layoutWidth() const {
        return width() > 0 ? static_cast<qreal>(width()) : kDebugDesignWidthPx;
    }

    qreal debugCardWidthForWidth(qreal canvasWidth) const {
        return std::max(80.0, canvasWidth - 2.0 * kDebugCardX);
    }

    qreal debugPreviewBorderWidthForWidth(qreal canvasWidth) const {
        return std::max(1.0,
                        debugCardWidthForWidth(canvasWidth) -
                                2.0 * (kDebugPreviewBorderX - kDebugCardX));
    }

    qreal debugPreviewBorderHeightForWidth(qreal canvasWidth) const {
        return debugPreviewBorderWidthForWidth(canvasWidth) / cameraAspectRatio();
    }

    qreal debugStatusRightHandYForWidth(qreal canvasWidth) const {
        return kDebugPreviewBorderY +
               debugPreviewBorderHeightForWidth(canvasWidth) +
               kDebugStatusTopGap;
    }

    qreal debugStatusLeftHandYForWidth(qreal canvasWidth) const {
        return debugStatusRightHandYForWidth(canvasWidth) + kDebugStatusRowGap;
    }

    qreal debugCardHeightForWidth(qreal canvasWidth) const {
        const qreal dynamicHeight =
                debugStatusLeftHandYForWidth(canvasWidth) +
                kDebugStatusBottomPadding -
                kDebugCardY;
        return std::max(kDebugCardBaseHeight, dynamicHeight);
    }

    qreal debugDesignHeightForWidth(qreal canvasWidth) const {
        return std::max(kDebugDesignBaseHeightPx,
                        kDebugCardY + debugCardHeightForWidth(canvasWidth));
    }

    QRectF debugCardRect() const {
        return QRectF(kDebugCardX,
                      kDebugCardY,
                      debugCardWidthForWidth(layoutWidth()),
                      debugCardHeightForWidth(layoutWidth()));
    }

    // Use the MediaPipe accept-window aspect ratio instead of the raw camera
    // aspect ratio. The debug preview only visualizes the accepted normalized
    // coordinate range, so the display ratio must account for the X/Y crop.
    qreal cameraAspectRatio() const {
        const int sourceW = debugFrameWidth();
        const int sourceH = debugFrameHeight();
        if (sourceW > 0 && sourceH > 0) {
            const qreal acceptWidth =
                    std::max<qreal>(0.001,
                                    kMediaPipeAcceptXMax - kMediaPipeAcceptXMin);
            const qreal acceptHeight =
                    std::max<qreal>(0.001,
                                    kMediaPipeAcceptYMax - kMediaPipeAcceptYMin);
            return static_cast<qreal>(sourceW) * acceptWidth /
                   (static_cast<qreal>(sourceH) * acceptHeight);
        }
        return 4.0 * (kMediaPipeAcceptXMax - kMediaPipeAcceptXMin) /
               (3.0 * (kMediaPipeAcceptYMax - kMediaPipeAcceptYMin));
    }

    QRectF debugPreviewBorderRect() const {
        const qreal canvasWidth = layoutWidth();
        return QRectF(kDebugCardX + (kDebugPreviewBorderX - kDebugCardX),
                      kDebugPreviewBorderY,
                      debugPreviewBorderWidthForWidth(canvasWidth),
                      debugPreviewBorderHeightForWidth(canvasWidth));
    }

    qreal debugStatusRightHandY() const {
        return debugStatusRightHandYForWidth(layoutWidth());
    }

    qreal debugStatusLeftHandY() const {
        return debugStatusLeftHandYForWidth(layoutWidth());
    }

    qreal debugCardHeight() const {
        return debugCardHeightForWidth(layoutWidth());
    }

    qreal debugDesignHeight() const {
        return debugDesignHeightForWidth(layoutWidth());
    }

    // Keep the outer debug window height in sync with the content width. The
    // content widget owns the aspect-ratio calculation, while the top-level
    // window also includes the custom title bar, so resize by height delta.
    void resizeDockHeightToContentWidth() {
        QWidget* dockWindow = window();
        if (!dockWindow || mResizingDockHeight) {
            return;
        }

        const int targetContentHeight =
                static_cast<int>(std::ceil(debugDesignHeight()));
        if (targetContentHeight <= 0 || targetContentHeight == height()) {
            return;
        }

        const int targetWindowHeight =
                dockWindow->height() + targetContentHeight - height();
        if (targetWindowHeight == dockWindow->height()) {
            return;
        }
        mResizingDockHeight = true;
        dockWindow->resize(dockWindow->width(), targetWindowHeight);
        mResizingDockHeight = false;
    }

    bool isInResizeGripHotZone(const QPointF& pos) const {
        return pos.x() >= width() - kDebugResizeGripHotZonePx &&
               pos.y() >= height() - kDebugResizeGripHotZonePx;
    }

    qreal debugPreviewBackHeight() const {
        return debugPreviewBorderRect().bottom() -
               kDebugContentTop +
               kDebugPreviewBackBottomPadding;
    }

    // Draw the card background, the preview-area backplate, and the card
    // border before landmarks and status text are painted on top.
    void drawDebugSurface(QPainter& painter) const {
        const QRectF cardRect = debugCardRect();
        QPainterPath cardPath = debugContentPath(cardRect);
        painter.fillPath(cardPath, QColor("#232426"));

        painter.save();
        painter.setClipPath(cardPath);
        painter.fillRect(QRectF(kDebugCardX,
                                kDebugContentTop,
                                cardRect.width(),
                                debugPreviewBackHeight()),
                         QColor(255, 255, 255, 10));
        painter.restore();

        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(117, 117, 117, 102), 1.0));
        painter.drawPath(debugContentPath(QRectF(kDebugCardX - 0.5,
                                                 kDebugCardY - 0.5,
                                                 cardRect.width() + 1.0,
                                                 debugCardHeight() + 1.0)));
    }

    // Build the debug card shape used for fill, clipping, and border drawing.
    // The title bar owns the top rounded corners, so this content path only
    // rounds the bottom corners.
    QPainterPath debugContentPath(const QRectF& rect) const {
        QPainterPath path;
        const qreal radius = kDebugCardRadius;
        path.moveTo(rect.topLeft());
        path.lineTo(rect.topRight());
        path.lineTo(rect.right(), rect.bottom() - radius);
        path.quadTo(rect.bottomRight(), QPointF(rect.right() - radius, rect.bottom()));
        path.lineTo(rect.left() + radius, rect.bottom());
        path.quadTo(rect.bottomLeft(), QPointF(rect.left(), rect.bottom() - radius));
        path.lineTo(rect.topLeft());
        path.closeSubpath();
        return path;
    }

    // The preview border itself follows the camera aspect ratio, so normalized
    // landmarks can be projected into the full border without letterboxing.
    QRectF debugFrameRect(const QRectF& previewRect) const {
        if (previewRect.width() <= 0.0 || previewRect.height() <= 0.0) {
            return QRectF();
        }
        return previewRect;
    }

    // Project the normalized top-left and bottom-right corners independently.
    // This keeps debug overlays aligned with landmark projection even when the
    // destination frame has a different pixel size.
    static QRectF projectNormalizedRectToRect(const QRectF& normalizedRect,
                                              const QRectF& rect) {
        return QRectF(
                       projectNormalizedPointToRect(
                               QVector3D(normalizedRect.left(),
                                         normalizedRect.top(),
                                         0.0f),
                               rect),
                       projectNormalizedPointToRect(
                               QVector3D(normalizedRect.right(),
                                         normalizedRect.bottom(),
                                         0.0f),
                               rect))
                .normalized();
    }

    static HandSquareBounds handSquareBounds(const QVector<QVector3D>& points,
                                             int frameWidth,
                                             int frameHeight) {
        HandSquareBounds bounds;
        if (frameWidth <= 0 || frameHeight <= 0) {
            return bounds;
        }

        // Measure hand coverage against MediaPipe's accepted region, not the
        // whole camera frame. This matches the region used by edge warnings
        // and prevents out-of-range landmarks from enlarging the bounds.
        const qreal cropWidthPx =
                (kMediaPipeAcceptXMax - kMediaPipeAcceptXMin) * frameWidth;
        const qreal cropHeightPx =
                (kMediaPipeAcceptYMax - kMediaPipeAcceptYMin) * frameHeight;
        if (cropWidthPx <= 0.0 || cropHeightPx <= 0.0) {
            return bounds;
        }

        bool hasPoint = false;
        qreal minX = 0.0;
        qreal maxX = 0.0;
        qreal minY = 0.0;
        qreal maxY = 0.0;
        for (const QVector3D& point : points) {
            if (!isFiniteDebugPoint(point)) {
                continue;
            }

            // Clamp points in the dead zone to the accepted-region border
            // before converting them to crop-relative pixel coordinates.
            const qreal xPx =
                    (std::clamp<qreal>(point.x(),
                                        kMediaPipeAcceptXMin,
                                        kMediaPipeAcceptXMax) -
                     kMediaPipeAcceptXMin) *
                    frameWidth;
            const qreal yPx =
                    (std::clamp<qreal>(point.y(),
                                        kMediaPipeAcceptYMin,
                                        kMediaPipeAcceptYMax) -
                     kMediaPipeAcceptYMin) *
                    frameHeight;
            if (!hasPoint) {
                minX = maxX = xPx;
                minY = maxY = yPx;
                hasPoint = true;
            } else {
                minX = std::min(minX, xPx);
                maxX = std::max(maxX, xPx);
                minY = std::min(minY, yPx);
                maxY = std::max(maxY, yPx);
            }
        }
        if (!hasPoint) {
            return bounds;
        }

        const qreal sidePx = std::max(maxX - minX, maxY - minY);
        const qreal centerX = (minX + maxX) * 0.5;
        const qreal centerY = (minY + maxY) * 0.5;
        const auto squareStart = [](qreal center, qreal side, qreal extent) {
            const qreal start = center - side * 0.5;
            if (side >= extent) {
                // Preserve the square's center when it cannot fit in the
                // accepted region; callers clip the rendered result.
                return (extent - side) * 0.5;
            }
            // Otherwise, shift it only enough to keep the complete square
            // inside the accepted region.
            return std::clamp<qreal>(start, 0.0, extent - side);
        };
        const qreal squareLeftPx = squareStart(centerX, sidePx, cropWidthPx);
        const qreal squareTopPx = squareStart(centerY, sidePx, cropHeightPx);

        // A square avoids aspect-ratio changes in the visualization and makes
        // its area a stable proxy for the hand's apparent camera distance.
        bounds.normalizedRect = QRectF(
                kMediaPipeAcceptXMin + squareLeftPx / frameWidth,
                kMediaPipeAcceptYMin + squareTopPx / frameHeight,
                sidePx / frameWidth,
                sidePx / frameHeight);
        bounds.areaRatio = (sidePx * sidePx) / (cropWidthPx * cropHeightPx);
        bounds.valid = std::isfinite(bounds.areaRatio);
        return bounds;
    }

    // Return a bitmask for accept-window edges that have any landmark within
    // kDebugFrameEdgeWarningDistancePx in camera-frame pixels:
    // 1 = left, 2 = right, 4 = top, 8 = bottom.
    static int frameEdgeWarningEdges(const QVector<QVector3D>& points,
                                     int frameWidth,
                                     int frameHeight) {
        int edges = 0;
        if (frameWidth <= 0 || frameHeight <= 0) {
            return edges;
        }
        for (const QVector3D& point : points) {
            if (!isFiniteDebugPoint(point)) {
                continue;
            }
            const qreal distanceToLeftPx =
                    (point.x() - kMediaPipeAcceptXMin) * frameWidth;
            const qreal distanceToRightPx =
                    (kMediaPipeAcceptXMax - point.x()) * frameWidth;
            const qreal distanceToTopPx =
                    (point.y() - kMediaPipeAcceptYMin) * frameHeight;
            const qreal distanceToBottomPx =
                    (kMediaPipeAcceptYMax - point.y()) * frameHeight;
            if (distanceToLeftPx <=
                kDebugFrameEdgeWarningDistancePx) {
                edges |= 1;
            }
            if (distanceToRightPx <=
                kDebugFrameEdgeWarningDistancePx) {
                edges |= 2;
            }
            if (distanceToTopPx <=
                kDebugFrameEdgeWarningDistancePx) {
                edges |= 4;
            }
            if (distanceToBottomPx <=
                kDebugFrameEdgeWarningDistancePx) {
                edges |= 8;
            }
        }
        return edges;
    }

    // Draw the preview border and overlay red edge warnings when either hand
    // approaches the MediaPipe accept-window boundary.
    void drawDebugFrame(QPainter& painter, const QRectF& previewRect) const {
        const bool noHand = !mLeftAlive && !mRightAlive;
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(noHand ? QColor("#F2C300") : QColor("#757575"), 1.0));
        painter.drawRect(previewRect);

        if (noHand) {
            return;
        }

        int redEdges = 0;
        const int frameWidth = debugFrameWidth();
        const int frameHeight = debugFrameHeight();
        if (mLeftAlive) {
            redEdges |= frameEdgeWarningEdges(mLeftPoints,
                                              frameWidth,
                                              frameHeight);
        }
        if (mRightAlive) {
            redEdges |= frameEdgeWarningEdges(mRightPoints,
                                              frameWidth,
                                              frameHeight);
        }
        if (redEdges == 0) {
            return;
        }

        painter.setPen(QPen(QColor("#FF454B"), 2.0));
        if (redEdges & 1) {
            painter.drawLine(previewRect.topLeft(), previewRect.bottomLeft());
        }
        if (redEdges & 2) {
            painter.drawLine(previewRect.topRight(), previewRect.bottomRight());
        }
        if (redEdges & 4) {
            painter.drawLine(previewRect.topLeft(), previewRect.topRight());
        }
        if (redEdges & 8) {
            painter.drawLine(previewRect.bottomLeft(), previewRect.bottomRight());
        }
    }
    // Draw hand points in the debug panel.
    void drawDebugHands(QPainter& painter, const QRectF& frameRect) const {
        if (mLeftAlive) {
            drawHand(painter, mLeftPoints, frameRect, QColor("#4CAF50"),
                     QColor(76, 175, 80, 180));
            drawHandSquareDebug(painter,
                                mLeftPoints,
                                frameRect,
                                QColor("#4CAF50"),
                                debugFrameWidth(),
                                debugFrameHeight());
        }
        if (mRightAlive) {
            drawHand(painter, mRightPoints, frameRect, QColor("#2196F3"),
                     QColor(33, 150, 243, 180));
            drawHandSquareDebug(painter,
                                mRightPoints,
                                frameRect,
                                QColor("#2196F3"),
                                debugFrameWidth(),
                                debugFrameHeight());
        }
    }
    void drawDebugStatus(QPainter& painter) {
        drawStatusRow(painter,
                      debugStatusRightHandY(),
                      QColor("#009AF7"),
                      handTrackingDebugTr("Right Hand"),
                      handStatusLine(mRightPoints,
                                     mRightAlive,
                                     mRightOverlapState.active,
                                     mRightHandednessScore,
                                     true));
        drawStatusRow(painter,
                      debugStatusLeftHandY(),
                      QColor("#00B33E"),
                      handTrackingDebugTr("Left Hand"),
                      handStatusLine(mLeftPoints,
                                     mLeftAlive,
                                     mLeftOverlapState.active,
                                     mLeftHandednessScore,
                                     false));
    }

    void drawStatusRow(QPainter& painter,
                       qreal centerY,
                       const QColor& dotColor,
                       const QString& label,
                       const HandStatusLine& status) const {
        painter.setPen(Qt::NoPen);
        painter.setBrush(dotColor);
        painter.drawEllipse(QPointF(kDebugStatusDotX, centerY), 4.0, 4.0);

        QFont font = painter.font();
        font.setPixelSize(12);
        painter.setFont(font);
        painter.setPen(QColor(255, 255, 255, 191));
        const QFontMetrics fontMetrics(painter.font());
        const qreal actualLabelWidth = fontMetrics.horizontalAdvance(label);
        const qreal labelWidth = std::max<qreal>(
                kDebugStatusLabelMinWidth, actualLabelWidth);
        const QRectF labelRect(kDebugStatusLabelX,
                               centerY - 8.0,
                               labelWidth,
                               16.0);
        painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, label);

        const QColor valueColor = status.inactive
                                          ? QColor("#757575")
                                          : (status.warning
                                                     ? QColor("#F2C300")
                                                     : QColor(255, 255, 255, 115));
        const qreal valueX = std::max(
                kDebugStatusValueX,
                kDebugStatusLabelX + actualLabelWidth +
                        kDebugStatusLabelValueGap);
        const qreal valueRight =
                debugCardRect().right() - kDebugStatusValueRightPadding;
        const QRectF valueRect(valueX,
                               centerY - 8.0,
                               std::max<qreal>(0.0,
                                               valueRight - valueX),
                               16.0);
        QString valueText = status.text;
        const int valueWidth = static_cast<int>(valueRect.width());
        const QString ellipsis = QStringLiteral("...");
        if (fontMetrics.horizontalAdvance(valueText) > valueWidth) {
            while (!valueText.isEmpty() &&
                   fontMetrics.horizontalAdvance(valueText + ellipsis) > valueWidth) {
                valueText.chop(1);
            }
            valueText += ellipsis;
        }
        painter.setPen(valueColor);
        painter.drawText(valueRect,
                         Qt::AlignLeft | Qt::AlignVCenter,
                         valueText);
    }

    // Draw the MediaPipe 21-point skeleton from raw normalized coordinates.
    // Shared bone pairs define the lines, and shared required landmarks are
    // drawn larger to match the accept-window filtering anchors.
    static void drawHand(QPainter& painter,
                         const QVector<QVector3D>& points,
                         const QRectF& frameRect,
                         const QColor& pointColor,
                         const QColor& lineColor) {
        if (points.isEmpty()) {
            return;
        }

        painter.setPen(QPen(lineColor, 1.5, Qt::SolidLine, Qt::RoundCap,
                            Qt::RoundJoin));
        for (const auto& pair : kMediaPipeBonePairs) {
            if (pair[0] >= points.size() || pair[1] >= points.size()) {
                continue;
            }
            if (!isAcceptedDebugPoint(points[pair[0]]) ||
                !isAcceptedDebugPoint(points[pair[1]])) {
                continue;
            }
            painter.drawLine(projectNormalizedPointToRect(points[pair[0]], frameRect),
                             projectNormalizedPointToRect(points[pair[1]], frameRect));
        }

        painter.setPen(Qt::NoPen);
        painter.setBrush(pointColor);
        for (int i = 0; i < points.size(); ++i) {
            if (!isAcceptedDebugPoint(points[i])) {
                continue;
            }
            bool required = false;
            for (int requiredIndex : kMediaPipeRequiredLandmarks) {
                if (requiredIndex == i) {
                    required = true;
                    break;
                }
            }
            const qreal radius =
                    required ? kDebugRequiredPointRadiusPx : kDebugPointRadiusPx;
            painter.drawEllipse(projectNormalizedPointToRect(points[i], frameRect),
                                radius, radius);
        }
    }

    // Debug-only visualization for inspecting the hand's accepted-region
    // coverage. It draws the square used for distance diagnostics and, when
    // enabled, its area ratio. This must not affect tracking, filtering, or
    // guest hand-data output.
    static void drawHandSquareDebug(QPainter& painter,
                                    const QVector<QVector3D>& points,
                                    const QRectF& frameRect,
                                    const QColor& color,
                                    int frameWidth,
                                    int frameHeight) {
        if (!kDebugShowHandSquareBounds && !kDebugShowHandSquareAreaRatio) {
            return;
        }

        const HandSquareBounds bounds =
                handSquareBounds(points, frameWidth, frameHeight);
        if (!bounds.valid) {
            return;
        }

        const QRectF squareRect =
                projectNormalizedRectToRect(bounds.normalizedRect, frameRect);
        painter.save();
        painter.setClipRect(frameRect);
        if (kDebugShowHandSquareBounds) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(color, 1.5, Qt::DashLine));
            painter.drawRect(squareRect);
        }
        if (kDebugShowHandSquareAreaRatio) {
            QFont font = painter.font();
            font.setPixelSize(11);
            painter.setFont(font);
            const QString text = QStringLiteral("%1%").arg(
                    bounds.areaRatio * 100.0, 0, 'f', 1);
            const QFontMetrics fontMetrics(font);
            const QRectF textRect(
                    squareRect.left(),
                    std::max(frameRect.top(), squareRect.top() - 16.0),
                    fontMetrics.horizontalAdvance(text) + 8.0,
                    14.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 160));
            painter.drawRoundedRect(textRect, 2.0, 2.0);
            painter.setPen(color);
            painter.drawText(textRect.adjusted(4.0, 0.0, -4.0, 0.0),
                             Qt::AlignLeft | Qt::AlignVCenter,
                             text);
        }
        painter.restore();
    }

    // Append user-facing warnings for posture, handedness confidence, and
    // hand size in the cropped camera frame.
    static void appendWarningTexts(const QVector<QVector3D>& points,
                                   bool overlapActive,
                                   float handednessScore,
                                   int frameWidth,
                                   int frameHeight,
                                   QStringList* warnings) {
        if (!warnings) {
            return;
        }
        if (overlapActive ||
            handednessScore < kDebugHandednessConfidenceThreshold ||
            handtracking::IsHandTooHorizontal(points,
                                              frameWidth,
                                              frameHeight,
                                              kDebugHandAspectRatioThreshold)) {
            warnings->append(
                    handTrackingDebugTr("Please face your palm toward the camera"));
        }
        const HandSquareBounds bounds =
                handSquareBounds(points, frameWidth, frameHeight);
        if (bounds.valid) {
            if (bounds.areaRatio > kDebugHandSquareTooCloseAreaRatio) {
                warnings->append(handTrackingDebugTr(
                        "Move your hand farther from the camera"));
            } else if (bounds.areaRatio < kDebugHandSquareTooFarAreaRatio) {
                warnings->append(handTrackingDebugTr(
                        "Move your hand closer to the camera"));
            }
        }
    }

    HandStatusLine handStatusLine(const QVector<QVector3D>& points,
                                  bool alive,
                                  bool overlapActive,
                                  float handednessScore,
                                  bool isRight) {
        if (!alive) {
            return {isRight ? handTrackingDebugTr("No right hand captured")
                            : handTrackingDebugTr("No left hand captured"),
                    false,
                    true};
        }

        QStringList warnings;
        appendWarningTexts(points,
                           overlapActive,
                           handednessScore,
                           debugFrameWidth(),
                           debugFrameHeight(),
                           &warnings);
        return warningStatusLine(warnings,
                                 QDateTime::currentMSecsSinceEpoch(),
                                 isRight ? mRightWarningHoldState
                                         : mLeftWarningHoldState);
    }

    HandStatusLine warningStatusLine(const QStringList& rawWarningTexts,
                                     qint64 nowMs,
                                     WarningHoldState& holdState) {
        for (const QString& rawWarningText : rawWarningTexts) {
            bool found = false;
            for (WarningHoldEntry& entry : holdState.entries) {
                if (entry.text == rawWarningText) {
                    entry.expireAtMs = nowMs + kDebugWarningMinVisibleMs;
                    found = true;
                    break;
                }
            }
            if (!found) {
                holdState.entries.append(
                        {rawWarningText, nowMs + kDebugWarningMinVisibleMs});
            }
        }

        QStringList visibleWarnings;
        qint64 nextExpireAtMs = 0;
        for (int i = 0; i < holdState.entries.size();) {
            const WarningHoldEntry& entry = holdState.entries[i];
            const bool rawActive = rawWarningTexts.contains(entry.text);
            if (!rawActive && nowMs >= entry.expireAtMs) {
                holdState.entries.removeAt(i);
                continue;
            }

            visibleWarnings.append(entry.text);
            if (!rawActive &&
                (nextExpireAtMs == 0 || entry.expireAtMs < nextExpireAtMs)) {
                nextExpireAtMs = entry.expireAtMs;
            }
            ++i;
        }

        if (!visibleWarnings.isEmpty()) {
            if (nextExpireAtMs > 0) {
                scheduleWarningExpiryUpdate(nowMs, nextExpireAtMs);
            }
            return {visibleWarnings.join(QStringLiteral("; ")), true, false};
        }

        return {handTrackingDebugTr("Normal"), false, false};
    }

    void scheduleWarningExpiryUpdate(qint64 nowMs, qint64 expireAtMs) {
        if (expireAtMs <= nowMs ||
            (mWarningExpiryUpdateAtMs > nowMs &&
             mWarningExpiryUpdateAtMs <= expireAtMs)) {
            return;
        }

        mWarningExpiryUpdateAtMs = expireAtMs;
        QTimer::singleShot(static_cast<int>(expireAtMs - nowMs), this,
                           [this, expireAtMs]() {
                               if (mWarningExpiryUpdateAtMs != expireAtMs) {
                                   return;
                               }
                               mWarningExpiryUpdateAtMs = 0;
                               update();
                           });
    }

    QVector<QVector3D> mLeftPoints;
    QVector<QVector3D> mRightPoints;
    int mFrameWidth = 0;
    int mFrameHeight = 0;
    OverlapState mLeftOverlapState;
    OverlapState mRightOverlapState;
    WarningHoldState mLeftWarningHoldState;
    WarningHoldState mRightWarningHoldState;
    qint64 mWarningExpiryUpdateAtMs = 0;
    bool mLeftAlive = false;
    bool mRightAlive = false;
    float mLeftHandednessScore = 1.0f;
    float mRightHandednessScore = 1.0f;
    bool mResizingDockHeight = false;
    bool mResizingFromGrip = false;
    QPoint mResizeStartGlobalPos;
    QSize mResizeStartWindowSize;
};

class PicoHandCameraRootWidget : public QWidget {
public:
    PicoHandCameraRootWidget(QWidget* window, PicoHandCameraDebugWidget* content)
        : QWidget(window), mContent(content) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(new PicoHandCameraTitleBar(window));
        layout->addWidget(content);
    }

    QSize sizeHint() const override {
        const QSize contentHint = mContent ? mContent->sizeHint() : QSize();
        return QSize(contentHint.width(),
                     contentHint.height() +
                             static_cast<int>(kDebugDesignTitleHeightPx));
    }

private:
    PicoHandCameraDebugWidget* mContent = nullptr;
};
