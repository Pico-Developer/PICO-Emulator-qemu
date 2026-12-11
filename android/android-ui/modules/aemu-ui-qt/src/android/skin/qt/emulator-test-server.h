#ifndef EMULATORTESTSERVER_H
#define EMULATORTESTSERVER_H

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QSize>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QVector>

#include <memory>

class PicoUiCommandHandle;
class EmulatorQtWindow;
class SceneContainer;
class SyntheticHandInput;
class HandAuthoringStore;
class HmdPoseControl;
class QTimer;
class QWidget;

namespace android {
namespace emulation {
class AudioCaptureEngine;
}  // namespace emulation
}  // namespace android

// Local UI automation endpoint.
// Requests are either a legacy big-endian uint32 value of 1, or a big-endian
// uint32 value of 2 followed by a uint32 JSON size and the JSON payload.
// Every response is a big-endian uint32 JSON size followed by the JSON payload.
class EmulatorTestServer : public QObject {
public:
    EmulatorTestServer(EmulatorQtWindow* emulatorWindow,
                       PicoUiCommandHandle* cmdHandle,
                       QObject* parent);
    ~EmulatorTestServer() override;

private slots:
    void acceptConnection();
    void on_acceptError(QAbstractSocket::SocketError socketError);
    void on_disconnected();
    void on_readyRead();
    void onSceneAvailabilityChanged(bool enabled);
    void onSceneImmersiveValueChanged(int value);
    void onAudioOutputCaptureTimeout();
    void advanceGuestTap();
    void purgeHandAuthoringCache();

private:
    class AudioOutputProbeCapturer;
    enum class GuestTapStage {
        Idle,
        Aiming,
        Aimed,
        Pressed,
        Dragging,
        HoldingAfterMove,
        Completed,
        Failed,
    };
    struct GuestDragPoint {
        double x = 0.0;
        double y = 0.0;
        int atMs = 0;
    };

    void setListener();
    void processRequests(QTcpSocket* socket);
    qint64 writeResponse(QTcpSocket* socket, const QByteArray& payload);
    qint64 writeResponse(QTcpSocket* socket, const QJsonObject& response);
    void closeEmulatorAfterResponse(QTcpSocket* socket,
                                    bool advancedSettingsRestart = false);
    void closeEmulatorWindow();
    QString testData();
    QJsonObject testState();
    QJsonObject capabilitiesState() const;
    QJsonObject languageState() const;
    QJsonObject handleRequest(const QJsonObject& request);
    QJsonObject handleProbe(const QJsonObject& request);
    QJsonObject handleAudioOutputProbe(const QJsonObject& request,
                                       const QString& action);
    QJsonObject setHandGesture(const QJsonObject& request);
    // Immediate debug/authoring op: apply one custom 26-joint hand frame now
    // and keep re-sending it on the synthetic-hand frame timer for leaseMs.
    // Reuses the Gesture lease path; no sequence actionId lifecycle.
    QJsonObject setSyntheticHandFrame(const QJsonObject& request);
    QJsonObject setSyntheticHandFrames(const QJsonObject& request);
    // Chunked long-timeline transport: create a builder, append per-hand
    // keyframe chunks over several requests, then commit as one sequence
    // action (or discard). Builders are owned and bounded by this server.
    QJsonObject handTimelineCreate(const QJsonObject& request);
    QJsonObject handTimelineAppend(const QJsonObject& request);
    QJsonObject handTimelineCommit(const QJsonObject& request);
    QJsonObject handTimelineDiscard(const QJsonObject& request);
    // Named 26-joint pose registry for compact poseId references from
    // sequences/timelines/set_synthetic_hand_frame.
    QJsonObject handPosePut(const QJsonObject& request);
    QJsonObject handPoseGet(const QJsonObject& request);
    QJsonObject handPoseList(const QJsonObject& request);
    QJsonObject handPoseDelete(const QJsonObject& request);
    QJsonObject setGaze(const QJsonObject& request);
    QJsonObject releaseGaze(const QJsonObject& request);
    QJsonObject gazeState() const;
    bool syntheticGazeInputActive() const;
    QJsonObject startHandSequence(const QJsonObject& request);
    QJsonObject startHandTrajectory(const QJsonObject& request);
    QJsonObject getHandAction(const QJsonObject& request) const;
    QJsonObject stopHandAction(const QJsonObject& request);
    QJsonObject getHandCatalog(const QJsonObject& request) const;
    // Pure single/batch pose projection and authored-time timeline sampling.
    // Uses the execution evaluator, with reusable HMD/viewport context.
    // Legacy anchor_local/world_absolute projection inputs remain world data.
    QJsonObject projectHandPose(const QJsonObject& request);
    QJsonObject runHandAction(const QJsonObject& request);
    QJsonObject handActionState(quint64 actionId) const;
    QJsonObject syntheticHandState() const;
    QJsonObject sceneState() const;
    QJsonObject setScene(const QJsonObject& request);
    QJsonObject graphicsLevelState();
    QJsonObject setGraphicsLevel(const QJsonObject& request);
    QJsonObject setInteractionMode(const QJsonObject& request);
    QJsonObject startGuestTap(const QJsonObject& request);
    QJsonObject startGuestDrag(const QJsonObject& request);
    QJsonObject guestTapState() const;
    QJsonObject describeObject(QObject* object) const;
    QObject* findObject(const QJsonObject& request, QString* error) const;
    QList<QObject*> findObjectsByName(const QString& objectName) const;
    bool objectMatchesName(QObject* object, const QString& objectName) const;
    SceneContainer* findSceneContainer();
    void trackSceneContainer(SceneContainer* scene);
    bool openPane(const QString& pane, QString* error);
    bool closePane(const QString& pane, QString* error);
    bool stopAudioOutputCapture(bool timedOut);
    bool validateGuestTapMode(QString* error) const;
    bool dispatchGuestTapAim(QString* error);
    bool dispatchGuestTapPress(QString* error);
    bool dispatchGuestDragMove(QString* error);
    bool dispatchGuestTapRelease(QString* error);
    bool updateGuestDragPosition(int elapsedMs, QString* error);
    bool guestPointerActionActive() const;
    bool guestPointerPressed() const;
    bool syntheticHandInputActive() const;
    void advanceGuestActionId();
    void failGuestTap(const QString& error);
    void rememberGuestTapResult();
    void stopGuestTapForShutdown();

private:
    QTcpServer* m_pTcpServer = nullptr;
    QList<QTcpSocket*> m_nTcpClients;
    QHash<QTcpSocket*, QByteArray> mReceiveBuffers;
    EmulatorQtWindow* m_pEmulatorWindow = nullptr;
    PicoUiCommandHandle* m_pCmdHandle = nullptr;
    QPointer<SceneContainer> mSceneContainer;
    quint16 mPort = 20178;
    int mSceneImmersiveValue = 0;
    bool mCustomSceneRequestPending = false;
    std::unique_ptr<AudioOutputProbeCapturer> mAudioOutputCapturer;
    android::emulation::AudioCaptureEngine* mAudioCaptureEngine = nullptr;
    QTimer* mAudioCaptureTimer = nullptr;
    QTimer* mGuestTapTimer = nullptr;
    std::unique_ptr<HmdPoseControl> mHmdPoseControl;
    GuestTapStage mGuestTapStage = GuestTapStage::Idle;
    quint64 mGuestTapActionId = 0;
    QString mGuestTapSource;
    QString mGuestTapHand;
    QString mGuestTapError;
    QString mGuestActionType;
    QPoint mGuestTapPosition;
    QSize mGuestTapWindowSize;
    double mGuestTapNormalizedX = 0.0;
    double mGuestTapNormalizedY = 0.0;
    int mGuestTapHandValue = -1;
    int mGuestTapHoldMs = 0;
    QVector<GuestDragPoint> mGuestDragPath;
    QElapsedTimer mGuestDragClock;
    int mGuestDragSegmentIndex = 1;
    int mGuestDragHoldBeforeMoveMs = 0;
    int mGuestDragHoldAfterMoveMs = 0;
    int mGuestDragTotalDurationMs = 0;
    QHash<quint64, QJsonObject> mGuestTapHistory;
    QList<quint64> mGuestTapHistoryOrder;
    bool mAllowUiControl = false;
    bool mHasSceneImmersiveValue = false;
    bool mCloseRequested = false;
    bool mCloseStarted = false;
    bool mAdvancedSettingsRestartRequested = false;
    bool mAudioCaptureTimedOut = false;
#if ENABLE_HANDTRACKING
    std::unique_ptr<SyntheticHandInput> mSyntheticHandInput;
    std::unique_ptr<HandAuthoringStore> mHandAuthoringStore;
#endif
};

#endif  // EMULATORTESTSERVER_H
