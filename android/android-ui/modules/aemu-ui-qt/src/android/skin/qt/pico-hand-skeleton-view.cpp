#include "android/skin/qt/pico-hand-skeleton-view.h"

#include <QEvent>
#include <QPainter>
#include <QDateTime>
#include <QGuiApplication>
#include <QQuaternion>
#include <QShowEvent>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <new>

#ifdef __APPLE__
#include "android/skin/qt/mac-native-window.h"
#endif

#include "android/skin/qt/emulator-container.h"
#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/pico-handtracking-debug-window.h"
#include "android/skin/qt/handtracking/HandAlgParms.h"
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "android/skin/qt/handtracking/HandTrackingManager.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"
#include "android/skin/qt/pico-ui-command-handle.h"
#include "android/skin/qt/pico-hmd-simulator.h"
#include "android/skin/qt/pico-eyehand-simulator.h"
#include "android/utils/debug.h"
#include "handtracking/HandAlgWire.h"
#include "pico-hand-skeleton-view.h"

#define DEBUG 1
#if DEBUG
#define logw(fmt, ...) dwarning(fmt, ##__VA_ARGS__)
#else
#define logw(fmt, ...) ((void)0)
#endif

#define MAX_PLAM_LENGTH 0.4
#define MIN_PLAM_LENGTH 0.01

constexpr int kMacStartupSkipPaintFrames = 5;

constexpr float kGazeTopWristY = 2.0f / 3.0f;
constexpr float kGazeYOffset = 0.03f;

static int cameraFrameIntervalMs() {
    return std::max(1, HandRuntimeConfig::getNormalFrameIntervalMs());
}

static const char* handName(bool isRight) {
    return isRight ? "right" : "left";
}

namespace {

QRectF viewportRectInWindow(int windowW,
                            int windowH,
                            int viewportW,
                            int viewportH) {
    if (windowW <= 0 || windowH <= 0 || viewportW <= 0 || viewportH <= 0) {
        return QRectF();
    }
    const qreal scale = std::min((qreal)windowW / (qreal)viewportW,
                                 (qreal)windowH / (qreal)viewportH);
    const qreal drawW = viewportW * scale;
    const qreal drawH = viewportH * scale;
    const qreal offsetX = (windowW - drawW) * 0.5;
    const qreal offsetY = (windowH - drawH) * 0.5;
    return QRectF(offsetX, offsetY, drawW, drawH);
}

float focalLengthPxFromHFov(int viewportW, double hfovDeg) {
    const double clampedHfovDeg = std::clamp(hfovDeg, 1.0, 179.0);
    const double hfovRad = clampedHfovDeg * M_PI / 180.0;
    return static_cast<float>(viewportW / (2.0 * std::tan(hfovRad * 0.5)));
}

QRect overlayReferenceGeometry(EmulatorQtWindow* emulatorWindow,
                               EmulatorContainer* container) {
    if (emulatorWindow) {
        return QRect(emulatorWindow->mapToGlobal(QPoint()), emulatorWindow->size());
    }
    if (container) {
        return QRect(container->mapToGlobal(QPoint()), container->size());
    }
    return {};
}

float eyeOffsetForDisplayMode(PicoUiCommandHandle* commandHandle) {
    if (!commandHandle || !commandHandle->hmdSimulator()) {
        return 0.0f;
    }
    const float halfEyeOffset = commandHandle->hmdSimulator()->eyeOffset() * 0.5f;
    switch (commandHandle->displayMode()) {
        case DisplayMode::LEFT_EYE:
            return halfEyeOffset;
        case DisplayMode::RIGHT_EYE:
            return -halfEyeOffset;
        case DisplayMode::BOTH_EYES:
        default:
            return 0.0f;
    }
}

bool isHandTrackingUiAllowed(EmulatorQtWindow* emulatorWindow,
                             bool runtimeHandtrackingEnabled) {
    return runtimeHandtrackingEnabled &&
           emulatorWindow && !emulatorWindow->isUserScreenMaskVisible();
}

// Cached camera and viewport parameters used for gaze projection.
struct ProjectionContext {
    QRectF drawRect;
    QVector3D cameraPos;
    QVector3D cameraRight;
    QVector3D cameraUp;
    QVector3D cameraForward;
    float fx = 0.0f;
    float fy = 0.0f;
    float cx = 0.0f;
    float cy = 0.0f;
    qreal drawScale = 1.0;
};

// Build the ProjectionContext used to project 3D points to emulator window coordinates.
bool makeProjectionContext(EmulatorQtWindow* emulatorWindow,
                           int overlayWidth,
                           int overlayHeight,
                           ProjectionContext* outContext) {
    if (!outContext || overlayWidth <= 0 || overlayHeight <= 0) {
        return false;
    }
    const int viewportW =
            HandRuntimeConfig::getViewportW() > 0 ? HandRuntimeConfig::getViewportW()
                                                  : overlayWidth;
    const int viewportH =
            HandRuntimeConfig::getViewportH() > 0 ? HandRuntimeConfig::getViewportH()
                                                  : overlayHeight;
    outContext->drawRect = viewportRectInWindow(overlayWidth, overlayHeight,
                                                viewportW, viewportH);
    if (outContext->drawRect.isEmpty()) {
        return false;
    }

    QQuaternion hmdRot;
    float hfovDeg = 90.0f;
    if (emulatorWindow && emulatorWindow->picoUiCommandHandle() &&
        emulatorWindow->picoUiCommandHandle()->hmdSimulator()) {
        auto* hmd = emulatorWindow->picoUiCommandHandle()->hmdSimulator();
        outContext->cameraPos = hmd->hmdPosition();
        hmdRot = hmd->hmdOrientation();
        hfovDeg = hmd->horizontalFov();
    } else {
        hmdRot = QQuaternion((float)HandRuntimeConfig::getHmdRotW(),
                             (float)HandRuntimeConfig::getHmdRotX(),
                             (float)HandRuntimeConfig::getHmdRotY(),
                             (float)HandRuntimeConfig::getHmdRotZ());
        outContext->cameraPos = QVector3D(
                (float)HandRuntimeConfig::getHmdPosX(),
                (float)HandRuntimeConfig::getHmdPosY(),
                (float)HandRuntimeConfig::getHmdPosZ());
        hfovDeg = (float)HandRuntimeConfig::getHFovDeg();
    }

    outContext->cameraRight =
            hmdRot.rotatedVector(QVector3D(1.0f, 0.0f, 0.0f));
    outContext->cameraUp =
            hmdRot.rotatedVector(QVector3D(0.0f, 1.0f, 0.0f));
    outContext->cameraForward =
            hmdRot.rotatedVector(QVector3D(0.0f, 0.0f, -1.0f));
    outContext->fx = focalLengthPxFromHFov(viewportW, hfovDeg);
    outContext->fy = outContext->fx;
    outContext->cx = viewportW * 0.5f;
    outContext->cy = viewportH * 0.5f;
    outContext->drawScale = outContext->drawRect.width() / (qreal)viewportW;
    return true;
}

// Project a 3D object position to 2D using the camera parameters in ProjectionContext.
// rel = (worldPos + eyeOffsetX) - cameraPos
// camX/Y/Z = dot(rel, cameraRight/Up/Forward)
// viewportX = fx * (camX / camZ) + cx, viewportY = cy - fy * (camY / camZ)
bool projectWorldPointToOverlay(const ProjectionContext& projection,
                                const QVector3D& worldPos,
                                float eyeOffsetX,
                                QPointF* outPos,
                                float* outDepth = nullptr) {
    if (!outPos) {
        return false;
    }
    const QVector3D rel =
            QVector3D(worldPos.x() + eyeOffsetX, worldPos.y(), worldPos.z()) -
            projection.cameraPos;
    const float camX = QVector3D::dotProduct(rel, projection.cameraRight);
    const float camY = QVector3D::dotProduct(rel, projection.cameraUp);
    const float camZ = QVector3D::dotProduct(rel, projection.cameraForward);
    if (!std::isfinite(camX) || !std::isfinite(camY) || !std::isfinite(camZ) ||
        camZ <= 1e-4f) {
        return false;
    }

    const float viewportX = projection.fx * (camX / camZ) + projection.cx;
    const float viewportY = projection.cy - projection.fy * (camY / camZ);
    *outPos = QPointF(projection.drawRect.left() + viewportX * projection.drawScale,
                      projection.drawRect.top() + viewportY * projection.drawScale);
    if (outDepth) {
        *outDepth = camZ;
    }
    return std::isfinite(outPos->x()) && std::isfinite(outPos->y());
}

}

PicoHandSkeletonView::PicoHandSkeletonView(EmulatorQtWindow* window, EmulatorContainer* container)
    : QFrame(container), mEmulatorWindow(window), mContainer(container) {
#ifdef __APPLE__
    Qt::WindowFlags baseFlag = Qt::Dialog;
#else
    Qt::WindowFlags baseFlag = Qt::Tool;
#endif
    setWindowFlags(baseFlag | Qt::FramelessWindowHint |
                   Qt::NoDropShadowWindowHint |
                   Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
    if (mEmulatorWindow) {
        mEmulatorWindow->installEventFilter(this);
    }
    if (mContainer) {
        mContainer->installEventFilter(this);
    }
    if (qGuiApp) {
        // Keep the floating debug dock from staying above other apps while the
        // emulator is inactive; restore it on focus only if hand tracking is
        // still enabled and the current operation mode allows the debug UI.
        QObject::connect(qGuiApp, &QGuiApplication::applicationStateChanged,
                         this, &PicoHandSkeletonView::handleApplicationStateChanged);
    }
}

bool PicoHandSkeletonView::isVisible() const {
    return QFrame::isVisible();
}

void PicoHandSkeletonView::handleApplicationStateChanged(Qt::ApplicationState state) {
    updateHandtrackingFocusedState();
    if (state != Qt::ApplicationActive) {
        if (mDebugCameraDock && mDebugCameraDock->isVisible()) {
            mDebugWindowRestoreOnFocus = true;
            mDebugWindowRestoreGeometry = mDebugCameraDock->geometry();
            mHasDebugWindowRestoreGeometry = !mDebugWindowRestoreGeometry.isEmpty();
            mDebugCameraDock->close();
        }
    } else if (mDebugWindowRestoreOnFocus) {
        mDebugWindowRestoreOnFocus = false;
        if (isHandTrackingUiAllowed(mEmulatorWindow,
                                    mRuntimeHandtrackingEnabled)) {
            showHandTrackingDebugWindow();
        } else {
            mHasDebugWindowRestoreGeometry = false;
        }
    }
}

void PicoHandSkeletonView::showForSkeleton() {
#if __APPLE__
    mMacPaintFrameCount = 0;
#endif
    show();
    update();
    setMouseTracking(false);
    mSkeletonTimer.stop();
    mSkeletonTimer.setInterval(cameraFrameIntervalMs());
    QObject::disconnect(&mSkeletonTimer, nullptr, this, nullptr);
    QObject::connect(&mSkeletonTimer, &QTimer::timeout, this, &PicoHandSkeletonView::onSkeletonTimerTick);
    mSkeletonTimer.start();
    syncGeometryToEmulatorWindow();
}

void PicoHandSkeletonView::showEvent(QShowEvent* event) {
    QFrame::showEvent(event);
#ifdef __APPLE__
    QWidget* parent = parentWidget();
    if (parent) {
        WId parentWid = parent->effectiveWinId();
        WId childWid = effectiveWinId();
        void* parentNSWindow = getNSWindow((void*)parentWid);
        void* childNSWindow = getNSWindow((void*)childWid);
        if (parentNSWindow && childNSWindow &&
            parentNSWindow != childNSWindow) {
            nsWindowAdopt(parentNSWindow, childNSWindow);
        }
    }
#endif
    if (mEmulatorWindow) {
        mEmulatorWindow->raisePicoUiWindowsAboveOverlays(true);
    }
}

bool PicoHandSkeletonView::eventFilter(QObject* watched, QEvent* event) {
    if ((watched == mContainer || watched == mEmulatorWindow) && event) {
        switch (event->type()) {
            case QEvent::Move:
            case QEvent::Resize:
            case QEvent::Show:
                syncGeometryToEmulatorWindow();
                break;
            case QEvent::WindowStateChange:
                updateHandtrackingFocusedState();
                break;
            default:
                break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void PicoHandSkeletonView::updateHandtrackingFocusedState() {
    if (!mEmulatorWindow || !mContainer) {
        return;
    }
    syncHandTrackingDebugWindowState(mRuntimeHandtrackingEnabled);
    const bool minimized = mContainer->windowState() & Qt::WindowMinimized;
    mEmulatorWindow->setHandtrackingFocused(
            !minimized &&
            QGuiApplication::applicationState() == Qt::ApplicationActive);
}

void PicoHandSkeletonView::syncGeometryToEmulatorWindow() {
    const QRect geometry = overlayReferenceGeometry(mEmulatorWindow, mContainer);
    if (!geometry.isEmpty()) {
        setGeometry(geometry);
    }
}

void PicoHandSkeletonView::reverseHandSize(const QVector<QVector3D>& normPoints,
                                           QVector<QPointF>& out,
                                           bool isRight) {
    const int n = normPoints.size();
    if (n == 0) return;
    out.resize(n);
    // If there are not enough points to compute the palm length, copy the original points directly.
    if (n <= (int)MIDDLE_FINGER_MCP) {
        for (int i = 0; i < n; ++i) {
            out[i] = QPointF(normPoints[i].x(), normPoints[i].y());
        }
        return;
    }
    // 0. Compute the original normalized length L.
    QPointF wrist = QPointF(normPoints[WRIST].x(), normPoints[WRIST].y());
    QPointF middle_mcp = QPointF(normPoints[MIDDLE_FINGER_MCP].x(), normPoints[MIDDLE_FINGER_MCP].y());
    double dx = (double)middle_mcp.x() - (double)wrist.x();
    double dy = (double)middle_mcp.y() - (double)wrist.y();
    double plam_length = std::sqrt(dx*dx + dy*dy);

    // 1. Compute the physical distance.
    // Use the MediaPipe calibration constant K = 0.123 (D = K / L).

    double depth = isRight ? HandRuntimeConfig::getPointerDepthRight()
                           : HandRuntimeConfig::getPointerDepthLeft();

    double real_distance_meters = HT_MEDIAPIPE_CALIBRATION_CONSTANT / depth;

    // 2. Map the depth to the reversed hand length.
    double reverseLength = real_distance_meters * (MAX_PLAM_LENGTH - MIN_PLAM_LENGTH) / (MAX_DEPTH_METERS - MIN_DEPTH_METERS);

    // Clamp the lower bound to prevent the UI from scaling too small.
    if (reverseLength <= MIN_PLAM_LENGTH) {
        reverseLength = MIN_PLAM_LENGTH;
    }
    // Clamp the upper bound to prevent the UI from scaling too large.
    if (reverseLength > MAX_PLAM_LENGTH) {
        reverseLength = MAX_PLAM_LENGTH;
    }

    // 3. Compute and apply the scale factor.
    double scale = reverseLength / std::max(plam_length, 1e-3);
    int sw = HandRuntimeConfig::getSourceW();
    int sh = HandRuntimeConfig::getSourceH();

    // 4. Scale around the wrist as the pivot.
    out[WRIST] = wrist;
    for (int i = 1; i < n; ++i) {
        QPointF distance(normPoints[i].x() - wrist.x(), normPoints[i].y() - wrist.y());
        // Note: x-axis scaling usually needs aspect-ratio correction (sw/sh) to keep the visual proportions consistent.
        out[i] = QPointF(wrist.x() + distance.x() * scale * sw / sh,
                         wrist.y() + distance.y() * scale);
    }
}

void PicoHandSkeletonView::updateView(const HandSkeletonOverlayMessage& message) {
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        clearOverlayState();
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (message.normalizedLandmarks.isEmpty()) {
        clearHandOverlayState(message.isRight);
        if (message.isRight) {
            mDebugNormRight.clear();
            mLastRightDebugTs = 0;
        } else {
            mDebugNormLeft.clear();
            mLastLeftDebugTs = 0;
        }
        if (!mEmulatorWindow || !mEmulatorWindow->isVisible() ||
            mEmulatorWindow->isWindowMinimized()) {
            return;
        }
        const bool leftDebugAlive =
                (mLastLeftDebugTs > 0) &&
                ((nowMs - mLastLeftDebugTs) <= mSkeletonTimeoutMs);
        const bool rightDebugAlive =
                (mLastRightDebugTs > 0) &&
                ((nowMs - mLastRightDebugTs) <= mSkeletonTimeoutMs);
        updateDebugCameraDock(leftDebugAlive, rightDebugAlive);
        return;
    }

    if (!mEmulatorWindow || !mEmulatorWindow->isVisible() || mEmulatorWindow->isWindowMinimized()) {
        return;
    }

    if (message.isRight) {
        reverseHandSize(message.normalizedLandmarks, mSkelCurrRight, true);
        mLastRightTs = nowMs;
        mRightPinchActive = message.pinchActive;
        mRightPinchStrength = message.pinchStrength;
        if (message.gazeDrawable) {
            mHasGazePos = updateGazeFromHand(message.normalizedLandmarks,
                                             true);
        } else {
            mHasGazePos = false;
        }
    } else {
        reverseHandSize(message.normalizedLandmarks, mSkelCurrLeft, false);
        mLastLeftTs = nowMs;
        mLeftPinchActive = message.pinchActive;
        mLeftPinchStrength = message.pinchStrength;
        const bool rightAlive = (mLastRightTs > 0) &&
                                ((nowMs - mLastRightTs) <= mSkeletonTimeoutMs);
        if (!rightAlive) {
            if (message.gazeDrawable) {
                mHasGazePos = updateGazeFromHand(message.normalizedLandmarks,
                                                 false);
            } else {
                mHasGazePos = false;
            }
        }
    }

    // The gaze overlay is driven by handtracking landmarks and is independent of the hand model display switch.
    if (!isVisible()) {
        showForSkeleton();
    }
    const bool leftDebugAlive =
            (mLastLeftDebugTs > 0) && ((nowMs - mLastLeftDebugTs) <= mSkeletonTimeoutMs);
    const bool rightDebugAlive =
            (mLastRightDebugTs > 0) && ((nowMs - mLastRightDebugTs) <= mSkeletonTimeoutMs);
    updateDebugCameraDock(leftDebugAlive, rightDebugAlive);
    if (!HandRuntimeConfig::isGuestHandtrackingEnabled()) {
        sendPinchIfChanged(message.isRight);
    }
    // The remapped pinch state is highly sensitive to pose, so both guest and host use the normalized pinch result.
}

void PicoHandSkeletonView::updateDebugView(const QVector<QVector3D>& normPoints,
                                           float handednessScore,
                                           bool isRight) {
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        clearOverlayState();
        return;
    }
    // Skip debug updates while the emulator window is hidden to avoid background dock repaints.
    if (!mEmulatorWindow || !mEmulatorWindow->isVisible() || mEmulatorWindow->isWindowMinimized()) {
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    ensureDebugCameraDock();
    if (mDebugCameraWidget) {
        mDebugCameraWidget->setHandednessScore(handednessScore, isRight);
    }
    // Empty points mean this hand has no raw landmarks; clear its cache and overlap state.
    if (normPoints.isEmpty()) {
        if (isRight) {
            mDebugNormRight.clear();
            mLastRightDebugTs = 0;
        } else {
            mDebugNormLeft.clear();
            mLastLeftDebugTs = 0;
        }
        if (mDebugCameraWidget) {
            mDebugCameraWidget->updateOverlapState({}, isRight);
        }
    } else if (isRight) {
        // Right-hand raw normalized landmarks are used for debug drawing and occlusion warnings.
        mDebugNormRight = normPoints;
        mLastRightDebugTs = nowMs;
        if (mDebugCameraWidget) {
            mDebugCameraWidget->updateOverlapState(normPoints, true);
        }
    } else {
        // Left-hand raw normalized landmarks are used for debug drawing and occlusion warnings.
        mDebugNormLeft = normPoints;
        mLastLeftDebugTs = nowMs;
        if (mDebugCameraWidget) {
            mDebugCameraWidget->updateOverlapState(normPoints, false);
        }
    }

    // Decide whether each hand should still be shown from its latest raw-landmark timestamp.
    const bool leftDebugAlive =
            (mLastLeftDebugTs > 0) && ((nowMs - mLastLeftDebugTs) <= mSkeletonTimeoutMs);
    const bool rightDebugAlive =
            (mLastRightDebugTs > 0) && ((nowMs - mLastRightDebugTs) <= mSkeletonTimeoutMs);
    // Sync cached points and alive state to the Camera Debug Dock.
    updateDebugCameraDock(leftDebugAlive, rightDebugAlive);
}

void PicoHandSkeletonView::hide() {
#if __APPLE__
    mMacPaintFrameCount = 0;
#endif
    QFrame::hide();
    setMouseTracking(false);
    mSkeletonTimer.stop();
}

void PicoHandSkeletonView::clearOverlayState() {
    mSkelCurrLeft.clear();
    mSkelCurrRight.clear();
    mBonePoseLeft.clear();
    mBonePoseRight.clear();
    mDebugNormLeft.clear();
    mDebugNormRight.clear();
    mLastLeftBoneTs = 0;
    mLastRightBoneTs = 0;
    mLastLeftTs = 0;
    mLastRightTs = 0;
    mLastLeftDebugTs = 0;
    mLastRightDebugTs = 0;
    mLeftPinchActive = false;
    mRightPinchActive = false;
    mLeftPinchStrength = 0.0f;
    mRightPinchStrength = 0.0f;
#if __APPLE__
    mMacPaintFrameCount = 0;
#endif
    mHasGazePos = false;
    mSkeletonTimer.stop();
    hideDebugCameraDock();
    update();
}
// Lazily create the Camera Debug Dock as a separate transparent tool window.
// Member pointers are assigned only after all child widgets are ready, so a
// failed allocation never leaves the dock in a partially initialized state.
void PicoHandSkeletonView::ensureDebugCameraDock() {
    if (mDebugCameraDock) {
        return;
    }
    auto* debugCameraDock =
            new (std::nothrow) QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint);
    if (!debugCameraDock) {
        logw("handtracking: failed to create camera debug dock window");
        return;
    }
    debugCameraDock->setWindowTitle(tr("Hand Tracking Debug"));
    debugCameraDock->setObjectName("MediaPipeCameraDebugDock");
    debugCameraDock->setAttribute(Qt::WA_StyledBackground, true);
    debugCameraDock->setAttribute(Qt::WA_TranslucentBackground, true);
    debugCameraDock->setWindowFlag(Qt::WindowMinimizeButtonHint, false);
    debugCameraDock->setWindowFlag(Qt::WindowMaximizeButtonHint, false);
    debugCameraDock->setStyleSheet(QStringLiteral(
            "#MediaPipeCameraDebugDock { background: transparent; border: none; }"));
    debugCameraDock->setMinimumSize(kDebugDockMinWidthPx, 0);
    debugCameraDock->setMaximumWidth(kDebugDockMaxWidthPx);
    auto* windowLayout = new (std::nothrow) QVBoxLayout(debugCameraDock);
    if (!windowLayout) {
        logw("handtracking: failed to create camera debug dock layout");
        delete debugCameraDock;
        return;
    }
    windowLayout->setContentsMargins(0, 0, 0, 0);
    windowLayout->setSpacing(0);
    // Content widget that actually draws raw landmarks and posture warnings.
    auto* debugCameraWidget =
            new (std::nothrow) PicoHandCameraDebugWidget(debugCameraDock);
    if (!debugCameraWidget) {
        logw("handtracking: failed to create camera debug content widget");
        delete debugCameraDock;
        return;
    }
    auto* debugCameraRoot =
            new (std::nothrow) PicoHandCameraRootWidget(debugCameraDock,
                                                        debugCameraWidget);
    if (!debugCameraRoot) {
        logw("handtracking: failed to create camera debug root widget");
        delete debugCameraDock;
        return;
    }
    windowLayout->addWidget(debugCameraRoot);
    debugCameraDock->resize(debugCameraRoot->sizeHint());
    mDebugCameraDock = debugCameraDock;
    mDebugCameraWidget = debugCameraWidget;
}

// Push the latest cached raw landmarks and per-hand alive state into the dock.
// The alive flags are timestamp based so one hand can remain visible while the
// other hand's signal is the only one updated in the current frame.
void PicoHandSkeletonView::updateDebugCameraDock(bool leftAlive, bool rightAlive) {
    ensureDebugCameraDock();
    if (!mDebugCameraDock || !mDebugCameraWidget) {
        return;
    }

    // Sync the latest raw-landmark cache and alive state to the dock content.
    mDebugCameraWidget->setHands(mDebugNormLeft, leftAlive,
                                 mDebugNormRight, rightAlive);
    // Place it at the emulator window's top-right corner on first show; after
    // that, preserve the user's dragged position.
    if (!mDebugCameraDockPositioned) {
        const QRect geometry = overlayReferenceGeometry(mEmulatorWindow, mContainer);
        if (!geometry.isEmpty()) {
            mDebugCameraDock->move(
                    geometry.right() - mDebugCameraDock->width() + 1 -
                            kDebugDockInitialOffsetPx,
                    geometry.top() + kDebugDockInitialOffsetPx);
            // Only lock the initial position after a valid reference geometry
            // is available; the emulator window may not be laid out yet.
            mDebugCameraDockPositioned = true;
        }
    }
}

// Show the Camera Debug Dock for an explicit user request. The window is
// restored to the saved focus-loss geometry when available, otherwise it keeps
// the first valid top-right placement from updateDebugCameraDock().
void PicoHandSkeletonView::showHandTrackingDebugWindow() {
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        hideDebugCameraDock();
        return;
    }
    ensureDebugCameraDock();
    if (!mDebugCameraDock || !mDebugCameraWidget) {
        return;
    }
    const bool restoreSavedGeometry = mHasDebugWindowRestoreGeometry &&
                                      !mDebugWindowRestoreGeometry.isEmpty();
    if (restoreSavedGeometry) {
        mDebugCameraDock->setGeometry(mDebugWindowRestoreGeometry);
        mDebugCameraDockPositioned = true;
    }

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const bool leftDebugAlive =
            (mLastLeftDebugTs > 0) &&
            ((nowMs - mLastLeftDebugTs) <= mSkeletonTimeoutMs);
    const bool rightDebugAlive =
            (mLastRightDebugTs > 0) &&
            ((nowMs - mLastRightDebugTs) <= mSkeletonTimeoutMs);
    updateDebugCameraDock(leftDebugAlive, rightDebugAlive);
    mDebugCameraDock->show();
    if (restoreSavedGeometry) {
        mDebugCameraDock->setGeometry(mDebugWindowRestoreGeometry);
        mHasDebugWindowRestoreGeometry = false;
    }
    raiseDebugWindowForUserRequest();
    if (!mSkeletonTimer.isActive()) {
        mSkeletonTimer.setInterval(cameraFrameIntervalMs());
        QObject::disconnect(&mSkeletonTimer, nullptr, this, nullptr);
        QObject::connect(&mSkeletonTimer, &QTimer::timeout, this, &PicoHandSkeletonView::onSkeletonTimerTick);
        mSkeletonTimer.start();
    }
}

// Camera dimensions arrive separately from raw landmarks. Update only the
// drawing aspect ratio here, then reuse the latest landmark timestamps to keep
// the dock content consistent.
void PicoHandSkeletonView::updateCameraFrameSize(int frameWidth,
                                                 int frameHeight) {
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        hideDebugCameraDock();
        return;
    }
    // Invalid dimensions do not update aspect ratio or trigger dock creation.
    if (frameWidth <= 0 || frameHeight <= 0) {
        return;
    }

    ensureDebugCameraDock();
    if (!mDebugCameraDock || !mDebugCameraWidget) {
        return;
    }

    // Pass only camera dimensions to preserve raw-landmark drawing ratio without copying RGBA pixels.
    mDebugCameraWidget->setCameraFrameSize(frameWidth, frameHeight);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    // Camera frame size and raw landmarks arrive through separate signals, so reuse the latest
    // landmark alive state here.
    const bool leftDebugAlive =
            (mLastLeftDebugTs > 0) && ((nowMs - mLastLeftDebugTs) <= mSkeletonTimeoutMs);
    const bool rightDebugAlive =
            (mLastRightDebugTs > 0) && ((nowMs - mLastRightDebugTs) <= mSkeletonTimeoutMs);
    updateDebugCameraDock(leftDebugAlive, rightDebugAlive);
}

// Centralized close path for the dock. It clears focus-restore state and drops
// the stays-on-top flag before closing to avoid stale floating-window behavior.
void PicoHandSkeletonView::hideDebugCameraDock() {
    // Close instead of hiding so the debug window never remains as a hidden
    // z-order participant.
    mDebugWindowRestoreOnFocus = false;
    mHasDebugWindowRestoreGeometry = false;
    if (mDebugCameraDock) {
        setDebugWindowStaysOnTop(false);
        mDebugCameraDock->close();
    }
}

// Lightweight raise used when the caller already knows the emulator is active.
void PicoHandSkeletonView::raiseDebugWindowIfEmulatorActive() {
    if (!mDebugCameraDock || !mDebugCameraDock->isVisible()) {
        return;
    }
    mDebugCameraDock->raise();
}

// User-triggered display should surface the dock above emulator overlays, but
// only while the Qt application is active so it does not cover other apps.
void PicoHandSkeletonView::raiseDebugWindowForUserRequest() {
    if (!mDebugCameraDock || !mDebugCameraDock->isVisible()) {
        return;
    }
    if (QGuiApplication::applicationState() != Qt::ApplicationActive) {
        return;
    }
    setDebugWindowStaysOnTop(true);
    mDebugCameraDock->raise();
}

// Toggling WindowStaysOnTopHint can recreate the native window. Preserve
// geometry and visibility so the dock does not jump or disappear.
void PicoHandSkeletonView::setDebugWindowStaysOnTop(bool enabled) {
    if (!mDebugCameraDock) {
        return;
    }
    const bool current =
            mDebugCameraDock->windowFlags().testFlag(Qt::WindowStaysOnTopHint);
    if (current == enabled) {
        return;
    }

    const QRect geometry = mDebugCameraDock->geometry();
    const bool wasVisible = mDebugCameraDock->isVisible();
    mDebugCameraDock->setWindowFlags(
            enabled ? (mDebugCameraDock->windowFlags() | Qt::WindowStaysOnTopHint)
                    : (mDebugCameraDock->windowFlags() & ~Qt::WindowStaysOnTopHint));
    mDebugCameraDock->setGeometry(geometry);
    if (wasVisible) {
        mDebugCameraDock->show();
        if (enabled) {
            mDebugCameraDock->raise();
        }
    }
}

// Keep overlay visibility tied to the same runtime state as hand tracking.
void PicoHandSkeletonView::syncHandTrackingDebugWindowState(bool runtimeEnabled) {
    mRuntimeHandtrackingEnabled = runtimeEnabled;
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        clearOverlayState();
    }
}

void PicoHandSkeletonView::clearHandOverlayState(bool isRight) {
    QVector<QPointF>& skeleton = isRight ? mSkelCurrRight : mSkelCurrLeft;
    QVector<HandJoint3D>& bonePose = isRight ? mBonePoseRight : mBonePoseLeft;
    qint64& lastTs = isRight ? mLastRightTs : mLastLeftTs;
    qint64& lastBoneTs = isRight ? mLastRightBoneTs : mLastLeftBoneTs;
    bool& pinchActive = isRight ? mRightPinchActive : mLeftPinchActive;
    float& pinchStrength = isRight ? mRightPinchStrength : mLeftPinchStrength;
    bool& pinchOn = isRight ? mRightPinchOn : mLeftPinchOn;
    const bool otherHandHasOverlay =
            isRight
                    ? (mLastLeftTs != 0 || mLastLeftBoneTs != 0 ||
                       !mSkelCurrLeft.isEmpty() || !mBonePoseLeft.isEmpty())
                    : (mLastRightTs != 0 || mLastRightBoneTs != 0 ||
                       !mSkelCurrRight.isEmpty() || !mBonePoseRight.isEmpty());
    const bool alreadyClear =
            skeleton.isEmpty() &&
            bonePose.isEmpty() &&
            lastTs == 0 &&
            lastBoneTs == 0 &&
            !pinchActive &&
            pinchStrength == 0.0f &&
            !pinchOn;
    if (alreadyClear && (otherHandHasOverlay || !mHasGazePos)) {
        return;
    }

    skeleton.clear();
    bonePose.clear();
    lastTs = 0;
    lastBoneTs = 0;
    pinchActive = false;
    pinchStrength = 0.0f;

    if (!HandRuntimeConfig::isGuestHandtrackingEnabled()) {
        sendPinchIfChanged(isRight);
    }
    if (mLastLeftTs == 0 && mLastRightTs == 0 &&
        mLastLeftBoneTs == 0 && mLastRightBoneTs == 0) {
        mHasGazePos = false;
    }
    update();
}

void PicoHandSkeletonView::updateBonePose(const HandStateForAlg& handState,
                                          bool isRight) {
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        clearOverlayState();
        return;
    }
    QVector<HandJoint3D>& bonePose = isRight ? mBonePoseRight : mBonePoseLeft;
    qint64& boneTs = isRight ? mLastRightBoneTs : mLastLeftBoneTs;
    if (handState.Status == 0) {
        bonePose.clear();
        boneTs = 0;
        update();
        return;
    }
    bonePose.resize(Hand_MaxBones);
    for (int i = 0; i < Hand_MaxBones; ++i) {
        const HandJointsLocation& joint = handState.BonePose[i];
        bonePose[i].worldPos = QVector3D(joint.pose.Position.x,
                                         joint.pose.Position.y,
                                         joint.pose.Position.z);
        bonePose[i].radius = joint.radius > 1e-4f ? joint.radius : 0.015f;
        bonePose[i].valid = (joint.locationFlags & 0xF) != 0;
    }
    boneTs = QDateTime::currentMSecsSinceEpoch();
    // Use the host receive time, not the guest timestamp, to keep alive checks consistent.
    if (isRight) {
        mLastRightTs = QDateTime::currentMSecsSinceEpoch();
    } else {
        mLastLeftTs = QDateTime::currentMSecsSinceEpoch();
    }
    // Ensure the overlay is visible.
    if (!isVisible()) {
        showForSkeleton();
    }
    // Ensure the timer is running when data arrives.
    if (!mSkeletonTimer.isActive()) {
        mSkeletonTimer.setInterval(cameraFrameIntervalMs());
        QObject::disconnect(&mSkeletonTimer, nullptr, this, nullptr);
        QObject::connect(&mSkeletonTimer, &QTimer::timeout, this, &PicoHandSkeletonView::onSkeletonTimerTick);
        mSkeletonTimer.start();
    }
}

void PicoHandSkeletonView::paintEvent(QPaintEvent*) {
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        return;
    }
#if __APPLE__
    // macOS: skip drawing during the first five frames after the overlay starts
    // so the transparent surface can settle before we paint image content.
    ++mMacPaintFrameCount;
    if (mMacPaintFrameCount <= kMacStartupSkipPaintFrames) {
        return;
    }
#endif

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    drawGazePoint(painter);

    if (HandRuntimeConfig::isShowPinchStatusOverlayEnabled()) {
        const bool rightAlive = (mLastRightTs > 0) && ((nowMs - mLastRightTs) <= mSkeletonTimeoutMs);
        const bool leftAlive = (mLastLeftTs > 0) && ((nowMs - mLastLeftTs) <= mSkeletonTimeoutMs);
        QString text;
        if (rightAlive || leftAlive) {
            // Prefer right-hand label if both are present.
            const bool pinch = rightAlive ? mRightPinchActive : mLeftPinchActive;
            const float strength = rightAlive ? mRightPinchStrength : mLeftPinchStrength;
            text = QString("%1 (%2)")
                           .arg(pinch ? "PINCH" : "OPEN")
                           .arg(strength, 0, 'f', 2);
        } else {
            text = "NO_HAND";
        }

        QFont f = painter.font();
        f.setPointSize(std::max(10, f.pointSize() + 2));
        f.setBold(true);
        painter.setFont(f);
        painter.setPen(Qt::white);
        painter.setBrush(Qt::NoBrush);
        painter.drawText(QPoint(18, 28), text);
    }
}

void PicoHandSkeletonView::onSkeletonTimerTick() {
    qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!isHandTrackingUiAllowed(mEmulatorWindow,
                                 mRuntimeHandtrackingEnabled)) {
        hideDebugCameraDock();
    }
    bool leftAlive = (mLastLeftTs > 0) && ((nowMs - mLastLeftTs) <= mSkeletonTimeoutMs);
    bool rightAlive = (mLastRightTs > 0) && ((nowMs - mLastRightTs) <= mSkeletonTimeoutMs);
    const bool leftBoneAlive =
            (mLastLeftBoneTs > 0) && ((nowMs - mLastLeftBoneTs) <= mSkeletonTimeoutMs);
    const bool rightBoneAlive =
            (mLastRightBoneTs > 0) && ((nowMs - mLastRightBoneTs) <= mSkeletonTimeoutMs);
    const bool leftDebugAlive =
            (mLastLeftDebugTs > 0) && ((nowMs - mLastLeftDebugTs) <= mSkeletonTimeoutMs);
    const bool rightDebugAlive =
            (mLastRightDebugTs > 0) && ((nowMs - mLastRightDebugTs) <= mSkeletonTimeoutMs);
    if (!leftDebugAlive) {
        mDebugNormLeft.clear();
    }
    if (!rightDebugAlive) {
        mDebugNormRight.clear();
    }
    updateDebugCameraDock(leftDebugAlive, rightDebugAlive);
    const bool debugWindowVisible =
            mDebugCameraDock && mDebugCameraDock->isVisible();
    if (!leftAlive && !rightAlive && !leftBoneAlive && !rightBoneAlive &&
        !leftDebugAlive && !rightDebugAlive && !debugWindowVisible) {
        if (QFrame::isVisible()) {
            QFrame::hide();
            setMouseTracking(false);
        }
        mSkeletonTimer.stop();
        return;
    }
    const int frameIntervalMs = cameraFrameIntervalMs();
    if (mSkeletonTimer.interval() != frameIntervalMs) {
        mSkeletonTimer.setInterval(frameIntervalMs);
    }
    update();
}

bool PicoHandSkeletonView::updateGazeFromHand(
        const QVector<QVector3D>& normPoints, bool isRight) {
    if (normPoints.size() <= (int)PINKY_MCP) {
        return false;
    }
    const int overlayWidth = width();
    const int overlayHeight = height();
    if (overlayWidth <= 0 || overlayHeight <= 0) {
        return false;
    }
    auto remapToFullRange = [](float value, bool isRight, float scale) -> float {
        constexpr float kBaseDeadZone = 0.1f;
        const float baseMinX = kBaseDeadZone;
        const float baseMaxX = 1.0f - kBaseDeadZone;
        const float clampedValue = std::clamp(value, baseMinX, baseMaxX);
        const float normalized =
                (clampedValue - baseMinX) / (baseMaxX - baseMinX);
        const float clampedScale = std::clamp(scale, 0.25f, 1.0f);
        const float effectiveMinX = isRight ? (1.0f - clampedScale) : 0.0f;
        const float effectiveMaxX = isRight ? 1.0f : clampedScale;
        const float clampedNormalized =
                std::clamp(normalized, effectiveMinX, effectiveMaxX);
        return (clampedNormalized - effectiveMinX) /
               (effectiveMaxX - effectiveMinX);
    };
    const float x = (normPoints[WRIST].x() +
                     normPoints[MIDDLE_FINGER_MCP].x() +
                     normPoints[RING_FINGER_MCP].x() +
                     normPoints[PINKY_MCP].x()) / 4.0f;
    const char* gazeMode = HandRuntimeConfig::isGuestHandtrackingEnabled()
            ? "guest"
            : "host";
    const float gazeOffsetScale = HandRuntimeConfig::getGazeOffsetScale();
    const float finalX = std::clamp(
            remapToFullRange(x, isRight, gazeOffsetScale), 0.0f, 1.0f);
    float finalY = 0.0f;
    bool hasProjectedAnchorY = false;
    const int handIndex = isRight ? 1 : 0;
    const QVector<HandJoint3D>& bonePose = isRight ? mBonePoseRight : mBonePoseLeft;
    const qint64 boneTs = isRight ? mLastRightBoneTs : mLastLeftBoneTs;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    // Use the selected anchor set to estimate the vertical gaze position when
    // projecting the latest 3D skeleton into the overlay. This path stays the
    // same regardless of whether the skeleton itself is currently rendered.
    static constexpr int kProjectedAnchorJointIndices[] = {
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT),
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT),
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT),
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT),
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT),
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT),
            static_cast<int>(XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT),
    };
    // Only project fresh skeleton data; stale 3D joints would keep driving Y
    // after the hand has stopped updating.
    if (boneTs > 0 && (nowMs - boneTs) <= mSkeletonTimeoutMs) {
        ProjectionContext projection;
        const float eyeOffsetX =
                mEmulatorWindow && mEmulatorWindow->picoUiCommandHandle()
                        ? eyeOffsetForDisplayMode(
                                  mEmulatorWindow->picoUiCommandHandle())
                        : 0.0f;
        float projectedAnchorYSum = 0.0f;
        int projectedAnchorCount = 0;
        if (makeProjectionContext(mEmulatorWindow, overlayWidth, overlayHeight,
                                  &projection)) {
            for (int jointIndex : kProjectedAnchorJointIndices) {
                if (jointIndex >= bonePose.size() || !bonePose[jointIndex].valid) {
                    continue;
                }
                QPointF projectedAnchorPos;
                if (!projectWorldPointToOverlay(projection,
                                                bonePose[jointIndex].worldPos,
                                                eyeOffsetX,
                                                &projectedAnchorPos)) {
                    continue;
                }
                projectedAnchorYSum +=
                        std::clamp((float)(projectedAnchorPos.y() / overlayHeight),
                                   0.0f, 1.0f);
                ++projectedAnchorCount;
            }
        }
        if (projectedAnchorCount > 0) {
            finalY = projectedAnchorYSum / projectedAnchorCount;
            hasProjectedAnchorY = true;
        }
    }
    // Keep the final gaze coordinate within the overlay bounds regardless of
    // which path produced it.
    finalY = std::clamp(finalY, 0.0f, 1.0f);
    const QPointF posF(finalX * overlayWidth, finalY * overlayHeight);

    const float filteredX = posF.x();
    const float filteredY = posF.y();
    const QPoint filteredPos(qRound(filteredX), qRound(filteredY));
    static int sGazeLogFrameCount[2] = {0, 0};
    ++sGazeLogFrameCount[handIndex];
    mGazePos = QPointF(filteredX, filteredY);
    if (mEmulatorWindow && mEmulatorWindow->picoUiCommandHandle() && mEmulatorWindow->picoUiCommandHandle()->eyeHandSimulator()) {
        int handType = isRight ? 1 : 0;
        mEmulatorWindow->picoUiCommandHandle()->eyeHandSimulator()->onGazeRotation(filteredPos, true, 0.0f, handType);
    }
    return true;
}
void PicoHandSkeletonView::sendPinchIfChanged(bool isRight) {
    static int sLeftHoldLogCount = 0;
    static int sRightHoldLogCount = 0;
    static int sLeftGapLogCount = 0;
    static int sRightGapLogCount = 0;
    static QPointF sLeftLastDragOut;
    static QPointF sRightLastDragOut;
    int& holdLogCount = isRight ? sRightHoldLogCount : sLeftHoldLogCount;
    int& gapLogCount = isRight ? sRightGapLogCount : sLeftGapLogCount;
    QPointF& lastDragOut = isRight ? sRightLastDragOut : sLeftLastDragOut;
    bool prev = isRight ? mRightPinchOn : mLeftPinchOn;
    bool curr = isRight ? mRightPinchActive : mLeftPinchActive;
    if (!mHasGazePos) {
        curr = false;
    }
    if (!mHasGazePos && !prev) {
        return;
    }
    if (mHasGazePos) {
        lastDragOut = mGazePos;
    }
    QPoint pos = lastDragOut.toPoint();
    const QString ts = QDateTime::currentDateTime().toString("HH:mm:ss.zzz");
    // handType: 0 left, 1 right (match PicoEyeHandSimulator::onHandPinchGesture)
    int64_t handType = isRight ? 1 : 0;
    if (curr) {
        if (!mHasGazePos) {
            return;
        }
        gapLogCount = 0;
        if (!prev) {
            holdLogCount = 0;
            logw("host pinch ts=%s hand=%s pos=(%d,%d)",
                 ts.toStdString().c_str(),
                 isRight ? "right" : "left",
                 pos.x(),
                 pos.y());
        } else {
            ++holdLogCount;
            if (holdLogCount <= 3 || (holdLogCount % 10) == 0) {
                logw("host pinch-hold ts=%s hand=%s pos=(%d,%d) hold_count=%d",
                     ts.toStdString().c_str(),
                     isRight ? "right" : "left",
                     pos.x(),
                     pos.y(),
                     holdLogCount);
            }
        }
        if (mEmulatorWindow && mEmulatorWindow->picoUiCommandHandle() && mEmulatorWindow->picoUiCommandHandle()->eyeHandSimulator()) {
            logw("host pinch FIRE -> onHandPinchGesture(down=true) hand=%s pos=(%d,%d)",
                 isRight ? "right" : "left", pos.x(), pos.y());
            mEmulatorWindow->picoUiCommandHandle()->eyeHandSimulator()->onHandPinchGesture(pos, true, handType, true);
        }
        if (isRight) {
            mRightPinchOn = true;
        } else {
            mLeftPinchOn = true;
        }
    }
    else if (prev) {
        qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        qint64 lastMs = isRight ? mRightLastChangeMs : mLeftLastChangeMs;
        holdLogCount = 0;
        ++gapLogCount;
        if (gapLogCount <= 3 || (gapLogCount % 10) == 0) {
            logw("host pinch-gap ts=%s hand=%s pos=(%d,%d) delta=%d debounce=%d gap_count=%d",
                 ts.toStdString().c_str(),
                 isRight ? "right" : "left",
                 pos.x(),
                 pos.y(),
                 (int)(nowMs - lastMs),
                 (int)mPinchDebounceMs,
                 gapLogCount);
        }
        if (nowMs - lastMs >= mPinchDebounceMs) {
            gapLogCount = 0;
            logw("host release FIRE -> onHandPinchGesture(down=false) ts=%s hand=%s pos=(%d,%d) delta=%d debounce=%d",
                 ts.toStdString().c_str(),
                 isRight ? "right" : "left",
                 pos.x(),
                 pos.y(),
                 (int)(nowMs - lastMs),
                 (int)mPinchDebounceMs);
            if (mEmulatorWindow && mEmulatorWindow->picoUiCommandHandle() && mEmulatorWindow->picoUiCommandHandle()->eyeHandSimulator()) {
                mEmulatorWindow->picoUiCommandHandle()->eyeHandSimulator()->onHandPinchGesture(pos, false, handType, true);
            }
            if (isRight) {
                mRightPinchOn = false;
            } else {
                mLeftPinchOn = false;
            }
            if (isRight) mRightLastChangeMs = nowMs; else mLeftLastChangeMs = nowMs;
        }
    } else {
        holdLogCount = 0;
        gapLogCount = 0;
    }
}

void PicoHandSkeletonView::drawGazePoint(QPainter& painter) {
    if (mHasGazePos) {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        const bool rightAlive =
                (mLastRightTs > 0) &&
                ((nowMs - mLastRightTs) <= mSkeletonTimeoutMs);
        const bool leftAlive =
                (mLastLeftTs > 0) &&
                ((nowMs - mLastLeftTs) <= mSkeletonTimeoutMs);
        if (!rightAlive && !leftAlive) {
            return;
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, 40));
        painter.drawEllipse(mGazePos, 4, 4);
        painter.setBrush(QColor(255, 255, 255, 100));
        painter.drawEllipse(mGazePos, 3, 3);
        painter.setBrush(Qt::black);
        painter.drawEllipse(mGazePos, 2, 2);
    }
}
