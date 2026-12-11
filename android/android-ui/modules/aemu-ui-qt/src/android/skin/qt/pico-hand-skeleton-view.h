#pragma once
#include <QFrame>
#include <QObject>
#include <QTimer>
#include <QVector>
#include <QVector3D>
#include <QPointF>
#include <QtCore>
#include "handtracking/HandAlgWire.h"

class EmulatorQtWindow;
class EmulatorContainer;
class QShowEvent;
class PicoHandCameraDebugWidget;
class QWidget;
struct HandSkeletonOverlayMessage;

class PicoHandSkeletonView : public QFrame {
    Q_OBJECT
public:
    PicoHandSkeletonView(EmulatorQtWindow* window, EmulatorContainer* container);
    bool isVisible() const;
    void showForSkeleton();
    void updateView(const HandSkeletonOverlayMessage& message);
    void updateDebugView(const QVector<QVector3D>& normPoints,
                         float handednessScore,
                         bool isRight);
    void updateBonePose(const HandStateForAlg& handState,
                        bool isRight);
    void updateCameraFrameSize(int frameWidth, int frameHeight);
    void showHandTrackingDebugWindow();
    void hideDebugCameraDock();
    void syncHandTrackingDebugWindowState(bool runtimeEnabled);
public slots:
    void hide();
    void onSkeletonTimerTick();
protected:
    void paintEvent(QPaintEvent* e) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
private:
    struct HandJoint3D {
        QVector3D worldPos;
        float radius = 0.0f;
        bool valid = false;
    };

    EmulatorQtWindow* mEmulatorWindow;
    EmulatorContainer* mContainer;
    void handleApplicationStateChanged(Qt::ApplicationState state);
    void updateHandtrackingFocusedState();
    void syncGeometryToEmulatorWindow();
    QVector<QPointF> mSkelCurrLeft;
    QVector<QPointF> mSkelCurrRight;
    QVector<HandJoint3D> mBonePoseLeft;
    QVector<HandJoint3D> mBonePoseRight;
    QVector<QVector3D> mDebugNormLeft;
    QVector<QVector3D> mDebugNormRight;
    qint64 mLastLeftBoneTs = 0;
    qint64 mLastRightBoneTs = 0;
    qint64 mLastLeftTs = 0;
    qint64 mLastRightTs = 0;
    qint64 mLastLeftDebugTs = 0;
    qint64 mLastRightDebugTs = 0;
    int mSkeletonTimeoutMs = 500;
    QTimer mSkeletonTimer;
    void drawGazePoint(QPainter& painter);
    void ensureDebugCameraDock();
    void updateDebugCameraDock(bool leftAlive, bool rightAlive);
    void raiseDebugWindowIfEmulatorActive();
    void raiseDebugWindowForUserRequest();
    void setDebugWindowStaysOnTop(bool enabled);
    void reverseHandSize(const QVector<QVector3D>& normPoints,
                         QVector<QPointF>& out,
                         bool isRight);
    bool updateGazeFromHand(const QVector<QVector3D>& normPoints,
                            bool isRight);
    void sendPinchIfChanged(bool isRight);
    void clearOverlayState();
    void clearHandOverlayState(bool isRight);
    bool mLeftPinchOn = false;
    bool mRightPinchOn = false;
    bool mLeftPinchActive = false;
    bool mRightPinchActive = false;
    float mLeftPinchStrength = 0.0f;
    float mRightPinchStrength = 0.0f;
    qint64 mLeftLastChangeMs = 0;
    qint64 mRightLastChangeMs = 0;
    int mPinchDebounceMs = 40;
    int mMacPaintFrameCount = 0;
    QPointF mGazePos;
    bool mHasGazePos = false;
    QWidget* mDebugCameraDock = nullptr;
    PicoHandCameraDebugWidget* mDebugCameraWidget = nullptr;
    bool mDebugCameraDockPositioned = false;
    bool mDebugWindowRestoreOnFocus = false;
    bool mHasDebugWindowRestoreGeometry = false;
    QRect mDebugWindowRestoreGeometry;
    bool mRuntimeHandtrackingEnabled = false;
};
