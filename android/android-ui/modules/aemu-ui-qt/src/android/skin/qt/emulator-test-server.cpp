#include "android/skin/qt/emulator-test-server.h"

#include "android/console.h"
#include "android/emulation/AudioCapture.h"
#include "android/emulation/AudioCaptureEngine.h"
#include "android/skin/qt/SceneContainer.h"
#include "android/skin/qt/bottom-tool-window.h"
#include "android/skin/qt/emulator-qt-window.h"      // for EmulatorQtWindow
#include "android/skin/qt/emulator-test-server-init.h"
#include "android/skin/qt/hand-input/hand-request-handler.h"
#include "android/skin/qt/emulator-test-server-utils.h"
#include "android/skin/qt/hand-input/synthetic-hand-constants.h"
#include "android/skin/qt/emulator-test-server-protocol.h"
#include "android/skin/qt/language-manager.h"
#include "android/skin/qt/left-tool-window.h"
#include "android/skin/qt/pico-common.h"
#include "android/skin/qt/pico-controller-simulator.h"
#include "android/skin/qt/pico-eyehand-simulator.h"
#include "android/skin/qt/pico-hmd-simulator.h"      // for PicoHmdSimulator
#include "android/skin/qt/pico-ui-command-handle.h"  // for PicoUiCommandHandle
#include "android/skin/qt/scene-data-manager.h"
#include "android/skin/qt/tool-window.h"

#include <QAbstractButton>
#include <QAbstractSlider>
#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QEventLoop>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointF>
#include <QQuaternion>
#include <QSet>
#include <QSignalBlocker>
#include <QSize>
#include <QStackedWidget>
#include <QStringList>
#include <QTimer>
#include <QVariant>
#include <QVector3D>
#include <QWidget>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <utility>

using namespace emulator_test_server;
#if ENABLE_HANDTRACKING
using synthetic_hand::kHandAuthoringPurgeIntervalMs;
#endif

namespace {

constexpr int kServerInitRetryDelayMs = 50;
constexpr int kServerInitMaxAttempts = 100;
constexpr int kCloseFlushTimeoutMs = 1000;
constexpr int kGuestStateProbeTimeoutMs = 3000;
constexpr int kGuestStateRequestIntervalMs = 250;
constexpr int kAudioOutputSampleRate = 48000;
constexpr int kAudioOutputBits = 16;
constexpr int kAudioOutputChannels = 2;
constexpr int kAudioOutputFrameBytes =
        kAudioOutputChannels * kAudioOutputBits / 8;
constexpr int kAudioCaptureDefaultTimeoutMs = 5000;
constexpr int kAudioCaptureMinTimeoutMs = 100;
constexpr int kAudioCaptureMaxTimeoutMs = 30000;
constexpr int kGuestTapAimIntervalMs = 15;
constexpr int kGuestTapDefaultHoldMs = 80;
constexpr int kGuestTapMinHoldMs = 60;
constexpr int kGuestTapMaxHoldMs = 2000;
constexpr int kGuestTapHistoryCapacity = 16;
constexpr int kGuestDragFrameIntervalMs = 16;
constexpr int kGuestDragMinDurationMs = 60;
constexpr int kGuestDragMaxDurationMs = 10000;
constexpr int kGuestDragMaxPoints = 64;
constexpr quint64 kMaxGuestTapActionId = (1ULL << 53) - 1;
constexpr double kAudioSilenceRmsThreshold = 0.001;
constexpr double kAudioMetricEpsilon = 1e-12;
constexpr char kActionModeProperty[] = "ActionModeProp";
constexpr char kScreenshotWindowAlias[] = "ScreenShotWindow";
constexpr char kLeftControllerAlias[] = "controllerModeLeftAction";
constexpr char kRightControllerAlias[] = "controllerModeRightAction";
constexpr char kEyeControllerAlias[] = "controllerModeEyeAction";
QPointer<EmulatorTestServer> sEmulatorTestServer;

QJsonArray vectorToJson(const QVector3D& vector) {
    QJsonArray result;
    result.append(vector.x());
    result.append(vector.y());
    result.append(vector.z());
    return result;
}

QString trackingModeName(TrackingMode mode) {
    switch (mode) {
        case TrackingMode::CONTROLLER_TRACKING:
            return "controller";
        case TrackingMode::EYE_HAND_TRACKING:
            return "eye_hand";
        case TrackingMode::UNKNOWN:
            return "unknown";
    }
    return "unknown";
}

void sendWidgetClick(QWidget* widget) {
    const QPointF position(widget->rect().center());
    QMouseEvent press(QEvent::MouseButtonPress, position, Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, position, Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);

    QCoreApplication::sendEvent(widget, &press);
    QCoreApplication::sendEvent(widget, &release);
}

int controllerModeForAlias(const QString& objectName) {
    if (objectName == kLeftControllerAlias) {
        return static_cast<int>(
                BottomToolWindow::TrackingMode::kLeftController);
    }
    if (objectName == kRightControllerAlias) {
        return static_cast<int>(
                BottomToolWindow::TrackingMode::kRightController);
    }
    if (objectName == kEyeControllerAlias) {
        return static_cast<int>(BottomToolWindow::TrackingMode::kEyeGesture);
    }
    return -1;
}

void createEmulatorTestServer(int attempt) {
    if (sEmulatorTestServer) {
        return;
    }

    EmulatorQtWindow* window = EmulatorQtWindow::getInstance();
    if (!window || !window->toolWindow() || !window->picoUiCommandHandle()) {
        QCoreApplication* application = QCoreApplication::instance();
        if (application && attempt < kServerInitMaxAttempts) {
            QTimer::singleShot(
                    kServerInitRetryDelayMs, application,
                    [attempt]() { createEmulatorTestServer(attempt + 1); });
        } else {
            qWarning() << "Emulator test server initialization timed out";
        }
        return;
    }

    sEmulatorTestServer = new EmulatorTestServer(
            window, window->picoUiCommandHandle(), window->toolWindow());
}

}  // namespace

class EmulatorTestServer::AudioOutputProbeCapturer final
    : public android::emulation::AudioCapturer {
public:
    AudioOutputProbeCapturer()
        : AudioCapturer(kAudioOutputSampleRate,
                        kAudioOutputBits,
                        kAudioOutputChannels) {}

    int onSample(void* buffer, int size) override {
        if (!buffer || size <= 0 || !mAccepting.load()) {
            return size;
        }

        const auto* bytes = static_cast<const uchar*>(buffer);
        std::lock_guard<std::mutex> lock(mMutex);
        mBytes += static_cast<quint64>(size);
        consumeBytes(bytes, size);
        return size;
    }

    bool good() override { return mAccepting.load(); }

    void setAccepting(bool accepting) { mAccepting.store(accepting); }

    QJsonObject metrics(bool timedOut) const {
        std::lock_guard<std::mutex> lock(mMutex);
        const long double frames = static_cast<long double>(mFrames);
        const double rmsLeft =
                mFrames ? std::sqrt(static_cast<double>(mLeftSquare / frames))
                        : 0.0;
        const double rmsRight =
                mFrames ? std::sqrt(static_cast<double>(mRightSquare / frames))
                        : 0.0;
        const double correlation = calculateCorrelation(frames);
        const double leftRightDb =
                20.0 * std::log10((rmsLeft + kAudioMetricEpsilon) /
                                  (rmsRight + kAudioMetricEpsilon));
        const double clippingRatio =
                mFrames ? static_cast<double>(mClippedSamples) /
                                  static_cast<double>(mFrames * 2)
                        : 0.0;

        QJsonObject format;
        format.insert("sampleRate", kAudioOutputSampleRate);
        format.insert("bits", kAudioOutputBits);
        format.insert("channels", kAudioOutputChannels);
        format.insert("encoding", "s16le");

        QJsonObject result;
        result.insert("running", mAccepting.load());
        result.insert("timedOut", timedOut);
        result.insert("format", format);
        result.insert("bytes", static_cast<double>(mBytes));
        result.insert("frames", static_cast<double>(mFrames));
        result.insert("capturedDurationMs",
                      static_cast<double>(mFrames) * 1000.0 /
                              static_cast<double>(kAudioOutputSampleRate));
        result.insert("rmsLeft", rmsLeft);
        result.insert("rmsRight", rmsRight);
        result.insert("peakLeft", mPeakLeft);
        result.insert("peakRight", mPeakRight);
        result.insert("leftRightDb", leftRightDb);
        result.insert("channelCorrelation", correlation);
        result.insert("clippingRatio", clippingRatio);
        result.insert("silent", rmsLeft < kAudioSilenceRmsThreshold &&
                                        rmsRight < kAudioSilenceRmsThreshold);
        return result;
    }

private:
    void consumeBytes(const uchar* bytes, int size) {
        if (mPendingSize > 0) {
            const int needed = kAudioOutputFrameBytes - mPendingSize;
            const int copied = std::min(needed, size);
            std::copy(bytes, bytes + copied, mPending.begin() + mPendingSize);
            mPendingSize += copied;
            bytes += copied;
            size -= copied;
            if (mPendingSize == kAudioOutputFrameBytes) {
                consumeFrame(mPending.data());
                mPendingSize = 0;
            }
        }

        while (size >= kAudioOutputFrameBytes) {
            consumeFrame(bytes);
            bytes += kAudioOutputFrameBytes;
            size -= kAudioOutputFrameBytes;
        }

        if (size > 0) {
            std::copy(bytes, bytes + size, mPending.begin());
            mPendingSize = size;
        }
    }

    void consumeFrame(const uchar* frame) {
        const qint16 left = qFromLittleEndian<qint16>(frame);
        const qint16 right = qFromLittleEndian<qint16>(frame + sizeof(qint16));
        constexpr long double kSampleScale = 32768.0;
        const long double normalizedLeft =
                static_cast<long double>(left) / kSampleScale;
        const long double normalizedRight =
                static_cast<long double>(right) / kSampleScale;

        ++mFrames;
        mLeftSum += normalizedLeft;
        mRightSum += normalizedRight;
        mLeftSquare += normalizedLeft * normalizedLeft;
        mRightSquare += normalizedRight * normalizedRight;
        mLeftRightProduct += normalizedLeft * normalizedRight;
        mPeakLeft = std::max(mPeakLeft,
                             std::abs(static_cast<double>(normalizedLeft)));
        mPeakRight = std::max(mPeakRight,
                              std::abs(static_cast<double>(normalizedRight)));
        if (left == std::numeric_limits<qint16>::min() ||
            left == std::numeric_limits<qint16>::max()) {
            ++mClippedSamples;
        }
        if (right == std::numeric_limits<qint16>::min() ||
            right == std::numeric_limits<qint16>::max()) {
            ++mClippedSamples;
        }
    }

    double calculateCorrelation(long double frames) const {
        if (mFrames < 2) {
            return 0.0;
        }
        const long double leftVariance =
                mLeftSquare - mLeftSum * mLeftSum / frames;
        const long double rightVariance =
                mRightSquare - mRightSum * mRightSum / frames;
        if (leftVariance <= kAudioMetricEpsilon ||
            rightVariance <= kAudioMetricEpsilon) {
            return 0.0;
        }
        const long double covariance =
                mLeftRightProduct - mLeftSum * mRightSum / frames;
        const double correlation = static_cast<double>(
                covariance / std::sqrt(leftVariance * rightVariance));
        return std::clamp(correlation, -1.0, 1.0);
    }

    mutable std::mutex mMutex;
    std::atomic<bool> mAccepting{false};
    std::array<uchar, kAudioOutputFrameBytes> mPending{};
    int mPendingSize = 0;
    quint64 mBytes = 0;
    quint64 mFrames = 0;
    quint64 mClippedSamples = 0;
    long double mLeftSum = 0.0;
    long double mRightSum = 0.0;
    long double mLeftSquare = 0.0;
    long double mRightSquare = 0.0;
    long double mLeftRightProduct = 0.0;
    double mPeakLeft = 0.0;
    double mPeakRight = 0.0;
};

void startEmulatorTestServer() {
    QCoreApplication* application = QCoreApplication::instance();
    if (!application) {
        return;
    }
    QTimer::singleShot(0, application, []() { createEmulatorTestServer(0); });
}

// HMD ownership is independent of synthetic hand input and available in
// builds without hand tracking. All methods run on the Qt UI thread.
class HmdPoseControl : public QObject {
public:
    explicit HmdPoseControl(PicoUiCommandHandle* commandHandle)
        : mCommandHandle(commandHandle) {
        mTimer.setTimerType(Qt::PreciseTimer);
        mTimer.setInterval(10);
        connect(&mTimer, &QTimer::timeout, this, &HmdPoseControl::advance);
    }
    ~HmdPoseControl() override { shutdown(); }
    bool active() const { return mStage == "running"; }

    QJsonObject readPose(const QJsonObject& request) const {
        QString error;
        if (!validateFields(request, {}, &error)) {
            return errorResponse(request, error);
        }
        PicoHMDSimulator* hmd = simulator();
        if (!hmd) {
            return errorResponse(request, "HMD simulator unavailable");
        }
        QJsonObject result = poseJson(hmd->hmdPosition(), hmd->hmdOrientation());
        const QByteArray content =
                QJsonDocument(result).toJson(QJsonDocument::Compact);
        result.insert("poseVersion", QString::fromLatin1(
                QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()));
        result.insert("space", "tracking");
        result.insert("forward", vectorToJson(hmd->hmdForwardVector()));
        result.insert("right", vectorToJson(hmd->hmdRightVector()));
        result.insert("up", vectorToJson(hmd->hmdUpVector()));
        const bool rightEye =
                mCommandHandle->displayMode() == DisplayMode::RIGHT_EYE;
        result.insert("eye", rightEye ? "right" : "left");
        result.insert("eyePositionMeters", vectorToJson(
                rightEye ? hmd->rightEyePosition() : hmd->leftEyePosition()));
        result.insert("eyeOffsetMeters", hmd->eyeOffset());
        result.insert("horizontalFovDegrees", hmd->horizontalFov());
        result.insert("verticalFovDegrees", hmd->verticalFov());
        return successResponse(request, result);
    }

    QJsonObject query(const QJsonObject& request, bool stop) {
        QString error;
        if (!validateFields(request, {"actionId"}, &error)) {
            return errorResponse(request, error);
        }
        const QJsonValue value = request.value("actionId");
        if (value.isUndefined() && !stop) {
            return successResponse(request, state());
        }
        const double id = value.toDouble(-1.0);
        if (!value.isDouble() || !std::isfinite(id) || id < 1.0 ||
            id > static_cast<double>(kMaxGuestTapActionId) ||
            std::floor(id) != id) {
            return errorResponse(request, "unknown HMD actionId");
        }
        const quint64 actionId = static_cast<quint64>(id);
        if (actionId == mActionId) {
            if (stop && active()) {
                finish("stopped", "requested");
            }
            return successResponse(request, state());
        }
        const auto previous = mHistory.constFind(actionId);
        if (previous == mHistory.cend()) {
            return errorResponse(request, "unknown HMD actionId");
        }
        return successResponse(request, previous.value());
    }

    QJsonObject start(const QJsonObject& request, bool relative) {
        QString error;
        const QSet<QString> fields = relative
                ? QSet<QString>{"translationMeters", "rotationDegrees",
                                "space", "durationMs", "easing"}
                : QSet<QString>{"positionMeters", "rotation"};
        if (!validateFields(request, fields, &error)) {
            return errorResponse(request, error);
        }
        if (active()) {
            return errorResponse(request, "another HMD action is active");
        }
        if (!runtimeReady()) {
            return errorResponse(request, "HMD simulator or booted Android pipe unavailable");
        }
        QVector3D targetPosition;
        QQuaternion targetRotation;
        int durationMs = 0;
        QString easing = "smoothstep";
        PicoHMDSimulator* hmd = simulator();
        const QVector3D startPosition = hmd->hmdPosition();
        const QQuaternion startRotation = hmd->hmdOrientation().normalized();
        if (relative) {
            if (!readMove(request, startPosition, startRotation,
                          &targetPosition, &targetRotation,
                          &durationMs, &easing, &error)) {
                return errorResponse(request, error);
            }
        } else if (!readVector(request.value("positionMeters"), 100.0,
                               &targetPosition) ||
                   !readRotation(request.value("rotation"), &targetRotation)) {
            return errorResponse(request, "positionMeters requires 3 finite values within [-100,100]; rotation requires a finite nonzero xyzw quaternion");
        }
        if (!boundedPosition(targetPosition) || !finiteRotation(targetRotation) ||
            (relative && (!boundedPosition(startPosition) ||
                          !finiteRotation(hmd->hmdOrientation())))) {
            return errorResponse(request, "HMD start or target pose is invalid or outside position limits");
        }
        if (QGuiApplication::mouseButtons() != Qt::NoButton ||
            QGuiApplication::keyboardModifiers() != Qt::NoModifier) {
            return errorResponse(request, "release host mouse buttons and modifiers before acquiring HMD input");
        }
        if (mActionId == kMaxGuestTapActionId) {
            return errorResponse(request, "HMD actionId capacity exhausted");
        }
        // No pose, native input or history mutation before all checks pass.
        ++mActionId;
        mStartPosition = startPosition;
        mStartRotation = startRotation;
        mTargetPosition = targetPosition;
        mTargetRotation = targetRotation;
        mPosition = startPosition;
        mRotation = startRotation;
        mDurationMs = durationMs;
        mElapsedMs = 0;
        mEasing = easing;
        mStage = "running";
        mEndReason.clear();
        mError.clear();
        mSubmitted = false;
        mSuppressedMouseButtons = Qt::NoButton;
        hmd->beginAutomatedPose();
        qApp->installEventFilter(this);
        if (!relative) {
            mPosition = targetPosition;
            mRotation = targetRotation;
            finish("completed", "target_reached");
        } else if (!hmd->submitAutomatedPose(mPosition, mRotation, true)) {
            finish("failed", "submission_failed");
        } else {
            mSubmitted = true;
            mClock.start();
            mTimer.start();
        }
        QJsonObject result = state();
        result.insert("accepted", true);
        return successResponse(request, result);
    }

    void shutdown() {
        if (active()) {
            finish("stopped", "server_shutdown");
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        Q_UNUSED(watched);
        switch (event->type()) {
            case QEvent::MouseMove:
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonRelease:
            case QEvent::MouseButtonDblClick:
                return filterMouseEvent(static_cast<QMouseEvent*>(event));
            default:
                break;
        }
        if (!active()) {
            return false;
        }
        switch (event->type()) {
            case QEvent::Wheel:
            case QEvent::KeyPress:
            case QEvent::KeyRelease:
            case QEvent::Shortcut:
            case QEvent::ShortcutOverride:
            case QEvent::TouchBegin:
            case QEvent::TouchUpdate:
            case QEvent::TouchEnd:
            case QEvent::TouchCancel:
            case QEvent::Gesture:
            case QEvent::GestureOverride:
            case QEvent::NativeGesture:
            case QEvent::TabletMove:
            case QEvent::TabletPress:
            case QEvent::TabletRelease:
            case QEvent::TabletEnterProximity:
            case QEvent::TabletLeaveProximity:
                event->accept();
                return true;
            default:
                return false;
        }
    }

private:
    bool filterMouseEvent(QMouseEvent* event) {
        if (active()) {
            mSuppressedMouseButtons = event->buttons();
            event->accept();
            return true;
        }
        if (mSuppressedMouseButtons == Qt::NoButton) {
            return false;
        }
        Qt::MouseButtons heldButtons = event->buttons();
        if (event->type() == QEvent::MouseButtonPress ||
            event->type() == QEvent::MouseButtonDblClick) {
            // A fresh press can rebase native drag coordinates when an old
            // release happened outside the application and was not observed.
            heldButtons &= ~Qt::MouseButtons(event->button());
        }
        const bool suppressed =
                (mSuppressedMouseButtons & heldButtons) != Qt::NoButton ||
                (event->type() == QEvent::MouseButtonRelease &&
                 mSuppressedMouseButtons.testFlag(event->button()));
        // If another button is pressed during a suppressed drag, its press
        // also remains hidden, so drain that button through its release too.
        mSuppressedMouseButtons =
                suppressed ? event->buttons() : Qt::NoButton;
        if (mSuppressedMouseButtons == Qt::NoButton && qApp) {
            qApp->removeEventFilter(this);
        }
        if (suppressed) {
            event->accept();
        }
        return suppressed;
    }

    PicoHMDSimulator* simulator() const {
        return mCommandHandle ? mCommandHandle->hmdSimulator() : nullptr;
    }
    bool runtimeReady() const {
        return simulator() && getConsoleAgents() &&
               getConsoleAgents()->picopipe && getConsoleAgents()->settings &&
               getConsoleAgents()->settings->guest_boot_completed();
    }
    static bool validateFields(const QJsonObject& request,
                               const QSet<QString>& fields, QString* error) {
        for (auto it = request.begin(); it != request.end(); ++it) {
            if (it.key() != "op" && it.key() != "action" &&
                it.key() != "version" && it.key() != "requestId" &&
                !fields.contains(it.key())) {
                *error = "unexpected HMD field: " + it.key();
                return false;
            }
        }
        return true;
    }
    static bool readVector(const QJsonValue& value, double limit,
                           QVector3D* result) {
        if (!value.isArray() || value.toArray().size() != 3) {
            return false;
        }
        const QJsonArray array = value.toArray();
        for (int i = 0; i < 3; ++i) {
            if (!array[i].isDouble() || !std::isfinite(array[i].toDouble()) ||
                std::abs(array[i].toDouble()) > limit) {
                return false;
            }
        }
        *result = QVector3D(array[0].toDouble(), array[1].toDouble(),
                            array[2].toDouble());
        return true;
    }
    static bool readRotation(const QJsonValue& value, QQuaternion* result) {
        if (!value.isArray() || value.toArray().size() != 4) {
            return false;
        }
        const QJsonArray array = value.toArray();
        double components[4];
        double scale = 0.0;
        for (int i = 0; i < 4; ++i) {
            if (!array[i].isDouble() || !std::isfinite(array[i].toDouble())) {
                return false;
            }
            components[i] = array[i].toDouble();
            scale = std::max(scale, std::abs(components[i]));
        }
        if (scale == 0.0) {
            return false;
        }
        double squaredNorm = 0.0;
        for (double& component : components) {
            component /= scale;
            squaredNorm += component * component;
        }
        const double norm = std::sqrt(squaredNorm);
        if (scale <= 1e-6 / norm) {
            return false;
        }
        *result = QQuaternion(components[3] / norm, components[0] / norm,
                              components[1] / norm, components[2] / norm);
        return true;
    }
    static bool boundedPosition(const QVector3D& position) {
        return std::isfinite(position.x()) && std::abs(position.x()) <= 100.0f &&
               std::isfinite(position.y()) && std::abs(position.y()) <= 100.0f &&
               std::isfinite(position.z()) && std::abs(position.z()) <= 100.0f;
    }
    static bool finiteRotation(const QQuaternion& rotation) {
        return std::isfinite(rotation.x()) && std::isfinite(rotation.y()) &&
               std::isfinite(rotation.z()) && std::isfinite(rotation.scalar()) &&
               rotation.length() > 1e-6f;
    }
    static QJsonObject poseJson(const QVector3D& position,
                               const QQuaternion& rotation) {
        QJsonObject result;
        result.insert("positionMeters", vectorToJson(position));
        result.insert("rotation", QJsonArray{rotation.x(), rotation.y(),
                                             rotation.z(), rotation.scalar()});
        return result;
    }
    static bool readMove(const QJsonObject& request,
                         const QVector3D& startPosition,
                         const QQuaternion& startRotation,
                         QVector3D* targetPosition,
                         QQuaternion* targetRotation,
                         int* durationMs, QString* easing, QString* error) {
        QVector3D translation;
        QVector3D degrees;
        if ((!request.contains("translationMeters") &&
             !request.contains("rotationDegrees")) ||
            (request.contains("translationMeters") &&
             !readVector(request.value("translationMeters"), 10.0, &translation)) ||
            (request.contains("rotationDegrees") &&
             !readVector(request.value("rotationDegrees"), 180.0, &degrees))) {
            *error = "move_hmd requires translationMeters[3] within [-10,10] or rotationDegrees[3] within [-180,180]";
            return false;
        }
        const QJsonValue space = request.value("space");
        const QJsonValue easingValue = request.value("easing");
        const QJsonValue duration = request.value("durationMs");
        if ((!space.isUndefined() && space != QJsonValue("local") &&
             space != QJsonValue("tracking")) ||
            (!easingValue.isUndefined() && easingValue != QJsonValue("linear") &&
             easingValue != QJsonValue("smoothstep")) ||
            (!duration.isUndefined() &&
             (!duration.isDouble() || !std::isfinite(duration.toDouble()) ||
              duration.toDouble() < 100 || duration.toDouble() > 30000 ||
              std::floor(duration.toDouble()) != duration.toDouble()))) {
            *error = "space must be local/tracking, easing linear/smoothstep and durationMs an integer within [100,30000]";
            return false;
        }
        *durationMs = duration.isUndefined() ? 400 : duration.toInt();
        *easing = easingValue.isUndefined() ? "smoothstep" : easingValue.toString();
        const bool local = space.isUndefined() || space.toString() == "local";
        const QQuaternion delta = QQuaternion::fromEulerAngles(degrees);
        *targetPosition = startPosition +
                (local ? startRotation.rotatedVector(translation) : translation);
        *targetRotation = (local ? startRotation * delta
                                 : delta * startRotation).normalized();
        return true;
    }
    QJsonObject state() const {
        QJsonObject result;
        result.insert("actionId", static_cast<double>(mActionId));
        result.insert("stage", mStage);
        result.insert("elapsedMs", mElapsedMs);
        result.insert("durationMs", mDurationMs);
        result.insert("startPose", poseJson(mStartPosition, mStartRotation));
        result.insert("targetPose", poseJson(mTargetPosition, mTargetRotation));
        result.insert("currentPose", poseJson(mPosition, mRotation));
        result.insert("endReason", mEndReason);
        result.insert("submitted", mSubmitted);
        result.insert("guestResultAvailable", false);
        if (!mError.isEmpty()) {
            result.insert("error", mError);
        }
        return result;
    }
    void finish(const QString& stage, const QString& reason) {
        mTimer.stop();
        mStage = stage;
        mEndReason = reason;
        PicoHMDSimulator* hmd = simulator();
        mSubmitted = hmd && hmd->submitAutomatedPose(mPosition, mRotation, true);
        if (!mSubmitted) {
            mStage = "failed";
            mError = "HMD final pose submission unavailable";
        }
        if (qApp) {
            mSuppressedMouseButtons |= QGuiApplication::mouseButtons();
            if (mSuppressedMouseButtons == Qt::NoButton) {
                qApp->removeEventFilter(this);
            }
        }
        mHistory.insert(mActionId, state());
        mHistoryOrder.append(mActionId);
        while (mHistoryOrder.size() > 16) {
            mHistory.remove(mHistoryOrder.takeFirst());
        }
    }
    void advance() {
        if (!active()) {
            return;
        }
        if (!runtimeReady()) {
            finish("failed", "runtime_unavailable");
            return;
        }
        mElapsedMs = static_cast<int>(
                std::min<qint64>(mClock.elapsed(), mDurationMs));
        if (mElapsedMs == mDurationMs) {
            mPosition = mTargetPosition;
            mRotation = mTargetRotation;
            finish("completed", "target_reached");
            return;
        }
        double t = static_cast<double>(mElapsedMs) / mDurationMs;
        if (mEasing == "smoothstep") {
            t = t * t * (3.0 - 2.0 * t);
        }
        const QVector3D position =
                mStartPosition * (1.0 - t) + mTargetPosition * t;
        const QQuaternion rotation =
                QQuaternion::slerp(mStartRotation, mTargetRotation, t);
        if (!simulator()->submitAutomatedPose(position, rotation, false)) {
            finish("failed", "submission_failed");
            return;
        }
        mPosition = position;
        mRotation = rotation;
        mSubmitted = true;
    }

    QPointer<PicoUiCommandHandle> mCommandHandle;
    QTimer mTimer;
    QElapsedTimer mClock;
    quint64 mActionId = 0;
    QString mStage = "idle";
    QString mEndReason, mError, mEasing;
    int mElapsedMs = 0;
    int mDurationMs = 0;
    bool mSubmitted = false;
    Qt::MouseButtons mSuppressedMouseButtons = Qt::NoButton;
    QVector3D mStartPosition, mTargetPosition, mPosition;
    QQuaternion mStartRotation, mTargetRotation, mRotation;
    QHash<quint64, QJsonObject> mHistory;
    QList<quint64> mHistoryOrder;
};

EmulatorTestServer::EmulatorTestServer(EmulatorQtWindow* emulatorWindow,
                                       PicoUiCommandHandle* cmdHandle,
                                       QObject* parent)
    : QObject(parent),
      m_pEmulatorWindow(emulatorWindow),
      m_pCmdHandle(cmdHandle) {
    bool portOk = false;
    const int configuredPort =
            qEnvironmentVariableIntValue("AEMU_TEST_SERVER_PORT", &portOk);
    const QString uiControl =
            qEnvironmentVariable("AEMU_TEST_SERVER_UI_CONTROL");

    if (portOk && configuredPort > 0 && configuredPort <= 65535) {
        mPort = static_cast<quint16>(configuredPort);
    }
    mAllowUiControl = true;//= uiControl == "1";
    mHmdPoseControl = std::make_unique<HmdPoseControl>(cmdHandle);
    mAudioCaptureTimer = new QTimer(this);
    mAudioCaptureTimer->setSingleShot(true);
    connect(mAudioCaptureTimer, &QTimer::timeout, this,
            &EmulatorTestServer::onAudioOutputCaptureTimeout);
    mGuestTapTimer = new QTimer(this);
    mGuestTapTimer->setSingleShot(true);
    mGuestTapTimer->setTimerType(Qt::PreciseTimer);
    connect(mGuestTapTimer, &QTimer::timeout, this,
            &EmulatorTestServer::advanceGuestTap);
#if ENABLE_HANDTRACKING
    mHandAuthoringStore = std::make_unique<HandAuthoringStore>();
    QTimer* authoringTimer = new QTimer(this);
    connect(authoringTimer, &QTimer::timeout, this,
            &EmulatorTestServer::purgeHandAuthoringCache);
    authoringTimer->start(kHandAuthoringPurgeIntervalMs);
    mSyntheticHandInput =
            std::make_unique<SyntheticHandInput>(emulatorWindow, cmdHandle);
#endif
    m_pTcpServer = new QTcpServer(this);
    setListener();
    connect(m_pTcpServer, &QTcpServer::newConnection, this,
            &EmulatorTestServer::acceptConnection);
    connect(m_pTcpServer, &QTcpServer::acceptError, this,
            &EmulatorTestServer::on_acceptError);
    connect(&SceneDataManager::instance(),
            &SceneDataManager::customScenePushFinished, this,
            [this](int, bool, const QString&) {
                if (!mCustomSceneRequestPending) {
                    return;
                }
                mCustomSceneRequestPending = false;
            });
    connect(m_pCmdHandle, &QObject::destroyed, this,
            [this]() { m_pCmdHandle = nullptr; });
    if (LeftToolWindow* leftToolWindow = m_pEmulatorWindow->leftToolWindow()) {
        connect(leftToolWindow, &LeftToolWindow::immersiveStateChanged, this,
                &EmulatorTestServer::onSceneAvailabilityChanged);
    }
    findSceneContainer();
    findObjectsByName(kScreenshotWindowAlias);
    findObjectsByName(kLeftControllerAlias);
    findObjectsByName(kRightControllerAlias);
    findObjectsByName(kEyeControllerAlias);
}

EmulatorTestServer::~EmulatorTestServer() {
    mHmdPoseControl->shutdown();
#if ENABLE_HANDTRACKING
    if (mSyntheticHandInput) {
        mSyntheticHandInput->stop();
    }
    if (m_pCmdHandle) {
        m_pCmdHandle->setHandModelVisibilityMode(QStringLiteral("auto"), nullptr);
    }
#endif
    stopGuestTapForShutdown();
    if (!stopAudioOutputCapture(false)) {
        qWarning() << "Failed to stop test server audio capture";
    }
    mAudioOutputCapturer.reset();

    const QList<QTcpSocket*> clients = m_nTcpClients;
    m_nTcpClients.clear();
    mReceiveBuffers.clear();
    for (QTcpSocket* socket : clients) {
        disconnect(socket, nullptr, this, nullptr);
        socket->close();
    }

    if (m_pTcpServer) {
        m_pTcpServer->close();
        delete m_pTcpServer;
    }
}

// The UI test endpoint is intentionally restricted to the local host.
void EmulatorTestServer::setListener() {
    if (!m_pTcpServer->listen(QHostAddress::LocalHost, mPort)) {
        qDebug() << m_pTcpServer->errorString();
        m_pTcpServer->close();
    } else {
        qDebug() << Q_FUNC_INFO << "listening";
    }
}

void EmulatorTestServer::acceptConnection() {
    while (m_pTcpServer->hasPendingConnections()) {
        QTcpSocket* tcpSocket = m_pTcpServer->nextPendingConnection();

        if (!tcpSocket) {
            continue;
        }
        m_nTcpClients.append(tcpSocket);
        mReceiveBuffers.insert(tcpSocket, QByteArray());
        connect(tcpSocket, &QTcpSocket::disconnected, this,
                &EmulatorTestServer::on_disconnected);
        connect(tcpSocket, &QTcpSocket::readyRead, this,
                &EmulatorTestServer::on_readyRead);
    }
}

void EmulatorTestServer::on_acceptError(
        QAbstractSocket::SocketError socketError) {
    qWarning() << QString("TcpServer abnormal: %1").arg(socketError);
}

void EmulatorTestServer::on_disconnected() {
    QTcpSocket* socket = qobject_cast<QTcpSocket*>(sender());
    if (!socket) {
        return;
    }

    m_nTcpClients.removeAll(socket);
    mReceiveBuffers.remove(socket);
    socket->deleteLater();
}

void EmulatorTestServer::on_readyRead() {
    QTcpSocket* socket = qobject_cast<QTcpSocket*>(sender());
    if (!socket) {
        return;
    }

    mReceiveBuffers[socket].append(socket->readAll());
    processRequests(socket);
}

void EmulatorTestServer::onSceneAvailabilityChanged(bool) {
    findSceneContainer();
}

void EmulatorTestServer::processRequests(QTcpSocket* socket) {
    QByteArray& buffer = mReceiveBuffers[socket];
    while (true) {
        const emulator_test_server::ParseResult parsed =
                emulator_test_server::takeRequest(&buffer);
        if (parsed.status == emulator_test_server::ParseStatus::NeedMoreData) {
            return;
        }
        if (parsed.status ==
            emulator_test_server::ParseStatus::UnsupportedCommand) {
            writeResponse(socket, errorResponse({}, "Unknown command"));
            continue;
        }
        if (parsed.status ==
            emulator_test_server::ParseStatus::PayloadTooLarge) {
            writeResponse(socket, errorResponse({}, "Request is too large"));
            return;
        }

        if (parsed.frame.command == emulator_test_server::kLegacyCommand) {
            writeResponse(socket, testData().toUtf8());
            continue;
        }

        QJsonObject request;
        QString error;
        if (!emulator_test_server::decodeJsonRequest(parsed.frame.payload,
                                                     &request, &error)) {
            writeResponse(socket, errorResponse({}, error));
            continue;
        }
        qDebug().noquote()
                << "Emulator test server request:"
                << QJsonDocument(request).toJson(QJsonDocument::Compact);

        const QJsonObject response = handleRequest(request);
        const qint64 queuedBytes = writeResponse(socket, response);
        if (response.value("ok").toBool() && queuedBytes >= 0) {
            const QString operation = requestOperation(request);
            if (operation == "close_emulator") {
                closeEmulatorAfterResponse(socket);
                return;
            }
            if (operation == "set_graphics_level" &&
                response.value("data")
                        .toObject()
                        .value("restartRequired")
                        .toBool()) {
                closeEmulatorAfterResponse(socket, true);
                return;
            }
        }
    }
}

qint64 EmulatorTestServer::writeResponse(QTcpSocket* socket,
                                         const QByteArray& payload) {
    return socket->write(emulator_test_server::encodeResponse(payload));
}

qint64 EmulatorTestServer::writeResponse(QTcpSocket* socket,
                                         const QJsonObject& response) {
    return socket->write(emulator_test_server::encodeResponse(response));
}

void EmulatorTestServer::closeEmulatorAfterResponse(
        QTcpSocket* socket,
        bool advancedSettingsRestart) {
    if (mCloseRequested) {
        return;
    }
    mCloseRequested = true;
    mAdvancedSettingsRestartRequested = advancedSettingsRestart;

    QPointer<QTcpSocket> guardedSocket(socket);
    auto closeWhenFlushed = [this, guardedSocket](qint64) {
        if (!guardedSocket || guardedSocket->bytesToWrite() == 0) {
            closeEmulatorWindow();
        }
    };
    connect(socket, &QTcpSocket::bytesWritten, this, closeWhenFlushed);
    connect(socket, &QTcpSocket::disconnected, this,
            [this]() { closeEmulatorWindow(); });
    socket->flush();
    if (socket->bytesToWrite() == 0) {
        closeEmulatorWindow();
    }

    QTimer::singleShot(kCloseFlushTimeoutMs, this,
                       [this]() { closeEmulatorWindow(); });
}

void EmulatorTestServer::closeEmulatorWindow() {
    if (mCloseStarted) {
        return;
    }
    if (mAdvancedSettingsRestartRequested) {
        mCloseStarted = true;
        QTimer::singleShot(0, m_pCmdHandle, [cmdHandle = m_pCmdHandle]() {
            cmdHandle->restartAfterAdvancedSettingsApplied();
        });
        return;
    }
    ToolWindow* toolWindow =
            m_pEmulatorWindow ? m_pEmulatorWindow->toolWindow() : nullptr;
    if (!toolWindow) {
        return;
    }
    mCloseStarted = true;
    QTimer::singleShot(0, toolWindow, [toolWindow]() {
        toolWindow->on_close_button_clicked();
    });
}

QString EmulatorTestServer::testData() {
    return QString::fromUtf8(
            QJsonDocument(testState()).toJson(QJsonDocument::Compact));
}

SceneContainer* EmulatorTestServer::findSceneContainer() {
    if (mSceneContainer) {
        return mSceneContainer;
    }

    const QWidgetList topLevelWidgets = QApplication::topLevelWidgets();
    for (QWidget* topLevelWidget : topLevelWidgets) {
        SceneContainer* scene = qobject_cast<SceneContainer*>(topLevelWidget);
        if (!scene) {
            scene = topLevelWidget->findChild<SceneContainer*>();
        }
        if (scene) {
            trackSceneContainer(scene);
            return scene;
        }
    }
    return nullptr;
}

void EmulatorTestServer::trackSceneContainer(SceneContainer* scene) {
    if (!scene || mSceneContainer == scene) {
        return;
    }

    mSceneContainer = scene;
    QAbstractSlider* slider =
            scene->findChild<QAbstractSlider*>("hSliderImmer");
    if (!slider) {
        return;
    }
    if (slider->isEnabled()) {
        mSceneImmersiveValue = slider->value();
        mHasSceneImmersiveValue = true;
    }
    connect(slider, &QAbstractSlider::valueChanged, this,
            &EmulatorTestServer::onSceneImmersiveValueChanged,
            Qt::UniqueConnection);
}

void EmulatorTestServer::onSceneImmersiveValueChanged(int value) {
    QAbstractSlider* slider = qobject_cast<QAbstractSlider*>(sender());
    if (slider && slider->isEnabled()) {
        mSceneImmersiveValue = value;
        mHasSceneImmersiveValue = true;
    }
}

QJsonObject EmulatorTestServer::testState() {
    QVector3D pos = m_pCmdHandle->hmdSimulator()->hmdPosition();
    QVector3D forward = m_pCmdHandle->hmdSimulator()->hmdForwardVector();
    QVector3D right = m_pCmdHandle->hmdSimulator()->hmdRightVector();
    QVector3D up = m_pCmdHandle->hmdSimulator()->hmdUpVector();
    float hFov = m_pCmdHandle->hmdSimulator()->horizontalFov();
    float vFov = m_pCmdHandle->hmdSimulator()->verticalFov();

    QSize winSize = m_pEmulatorWindow->size();

    QString posStr = QString("%1,%2,%3").arg(pos.x()).arg(pos.y()).arg(pos.z());
    QString forwardStr = QString("%1,%2,%3")
                                 .arg(forward.x())
                                 .arg(forward.y())
                                 .arg(forward.z());
    QString rightStr =
            QString("%1,%2,%3").arg(right.x()).arg(right.y()).arg(right.z());
    QString upStr = QString("%1,%2,%3").arg(up.x()).arg(up.y()).arg(up.z());
    QString hFovStr = QString("%1").arg(hFov);
    QString vFovStr = QString("%1").arg(vFov);

    QJsonObject rootObj, camObj;
    rootObj.insert("protocolVersion", kProtocolVersion);
    rootObj.insert("uiControlEnabled", mAllowUiControl);
    rootObj.insert("gazeInput", gazeState());
    rootObj.insert("port", mPort);
    camObj.insert("position", posStr);
    camObj.insert("forward", forwardStr);
    camObj.insert("right", rightStr);
    camObj.insert("up", upStr);
    camObj.insert("horizontalFov", hFovStr);
    camObj.insert("verticalFov", vFovStr);

    rootObj.insert("camera", camObj);

    QString sizeStr =
            QString("%1,%2").arg(winSize.width()).arg(winSize.height());
    rootObj.insert("window", sizeStr);

    QJsonObject hmdObj;
    hmdObj.insert("position", vectorToJson(pos));
    hmdObj.insert("forward", vectorToJson(forward));
    hmdObj.insert("right", vectorToJson(right));
    hmdObj.insert("up", vectorToJson(up));

    QJsonObject fovObj;
    fovObj.insert("horizontal", hFov);
    fovObj.insert("vertical", vFov);
    rootObj.insert("hmd", hmdObj);
    rootObj.insert("fov", fovObj);

    QJsonObject windowObj;
    windowObj.insert("width", winSize.width());
    windowObj.insert("height", winSize.height());

    QJsonObject interactionObj;
    interactionObj.insert("mode",
                          trackingModeName(m_pCmdHandle->trackingMode()));
    interactionObj.insert("trackingMode",
                          static_cast<int>(m_pCmdHandle->trackingMode()));
    interactionObj.insert("trackingModeName",
                          trackingModeName(m_pCmdHandle->trackingMode()));
    interactionObj.insert("keyboardInputOpen",
                          m_pCmdHandle->isKeyboardInputOpen());
    interactionObj.insert("controllerKeyOpen",
                          m_pCmdHandle->isControllerKeyOpen());
    interactionObj.insert("onlineHand",
                          static_cast<int>(m_pCmdHandle->onlineHand()));
    interactionObj.insert("displayMode",
                          static_cast<int>(m_pCmdHandle->displayMode()));

    QJsonObject sceneObj = sceneState();
    sceneObj.insert("created", false);
    sceneObj.insert("immersive", -1);
    SceneContainer* scene = findSceneContainer();
    const LeftToolWindow* leftToolWindow = m_pEmulatorWindow->leftToolWindow();
    if (scene) {
        QAbstractSlider* slider =
                scene->findChild<QAbstractSlider*>("hSliderImmer");
        if (!mHasSceneImmersiveValue) {
            mSceneImmersiveValue = slider ? slider->value() : 0;
            mHasSceneImmersiveValue = true;
        }
        sceneObj.insert("created", true);
        sceneObj.insert("visible", scene->isVisible());
        sceneObj.insert("immersive", mSceneImmersiveValue);
        sceneObj.insert("immersiveValue", mSceneImmersiveValue);
        sceneObj.insert("immersiveAvailable",
                        slider && slider->isEnabled());
    }
    sceneObj.insert("immersiveEnabled",
                    leftToolWindow && leftToolWindow->isImmersiveEnabled());

    QJsonObject inputObj;
    inputObj.insert("keyboard_capture", m_pCmdHandle->isKeyboardInputOpen());

    const QJsonObject handInputObj = syntheticHandState();
    const QJsonObject languageObj = languageState();
    const QJsonObject capabilitiesObj = capabilitiesState();
    const QJsonObject graphicsLevelObj = graphicsLevelState();

    rootObj.insert("interaction", interactionObj);
    rootObj.insert("scene", sceneObj);
    rootObj.insert("graphicsLevel", graphicsLevelObj);
    rootObj.insert("input", inputObj);
    rootObj.insert("inputAction", guestTapState());
    rootObj.insert("handInput", handInputObj);
    rootObj.insert("handModel", m_pCmdHandle->handModelVisibilityState());
    rootObj.insert("language", languageObj);
    rootObj.insert("capabilities", capabilitiesObj);

    QJsonObject stateObj;
    stateObj.insert("hmd", hmdObj);
    stateObj.insert("fov", fovObj);
    stateObj.insert("window", windowObj);
    stateObj.insert("interaction", interactionObj);
    stateObj.insert("scene", sceneObj);
    stateObj.insert("graphicsLevel", graphicsLevelObj);
    stateObj.insert("input", inputObj);
    stateObj.insert("inputAction", guestTapState());
    stateObj.insert("handInput", handInputObj);
    stateObj.insert("handModel", m_pCmdHandle->handModelVisibilityState());
    stateObj.insert("language", languageObj);
    stateObj.insert("capabilities", capabilitiesObj);
    rootObj.insert("state", stateObj);

    return rootObj;
}

QJsonObject EmulatorTestServer::capabilitiesState() const {
#if ENABLE_HANDTRACKING
    constexpr bool kSyntheticHandInputSupported = true;
#else
    constexpr bool kSyntheticHandInputSupported = false;
#endif
    return emulator_test_server::capabilityManifest(
            !languageState().value("locale").toString().isEmpty(),
            kSyntheticHandInputSupported);
}

QJsonObject EmulatorTestServer::languageState() const {
    const QString locale = LANGUAGE_MANAGER->getCurrentLanguage();
    QJsonObject language;
    language.insert("locale", locale);
    language.insert("stableLabel",
                    LANGUAGE_MANAGER->getLanguageDisplayName(locale));
    return language;
}

QList<QObject*> EmulatorTestServer::findObjectsByName(
        const QString& objectName) const {
    QList<QObject*> matches;
    QSet<QObject*> seen;
    const QWidgetList topLevelWidgets = QApplication::topLevelWidgets();
    for (QWidget* topLevelWidget : topLevelWidgets) {
        if (objectMatchesName(topLevelWidget, objectName)) {
            matches.append(topLevelWidget);
            seen.insert(topLevelWidget);
        }

        const QList<QObject*> children =
                topLevelWidget->findChildren<QObject*>();
        for (QObject* child : children) {
            if (objectMatchesName(child, objectName) &&
                !seen.contains(child)) {
                matches.append(child);
                seen.insert(child);
            }
        }
    }
    return matches;
}

bool EmulatorTestServer::objectMatchesName(
        QObject* object, const QString& objectName) const {
    if (object->objectName() == objectName) {
        return true;
    }

    bool matchesAlias = objectName == kScreenshotWindowAlias &&
                        object->inherits(kScreenshotWindowAlias);
    const int controllerMode = controllerModeForAlias(objectName);
    if (controllerMode >= 0) {
        QAction* action = qobject_cast<QAction*>(object);
        const QVariant mode =
                action ? action->property(kActionModeProperty) : QVariant();
        matchesAlias =
                mode.isValid() && mode.toInt() == controllerMode;
    }
    if (matchesAlias) {
        object->setObjectName(objectName);
    }
    return matchesAlias;
}

QObject* EmulatorTestServer::findObject(const QJsonObject& request,
                                        QString* error) const {
    QString objectName = request.value("target").toString();
    if (objectName.isEmpty()) {
        objectName = request.value("objectName").toString();
    }
    if (objectName.isEmpty()) {
        *error = "target is required";
        return nullptr;
    }

    const QString scopeObjectName = request.value("scopeObjectName").toString();
    const QByteArray className = request.value("className").toString().toUtf8();
    QList<QObject*> matches = findObjectsByName(objectName);
    for (auto it = matches.begin(); it != matches.end();) {
        QObject* object = *it;
        bool matchesScope = scopeObjectName.isEmpty();
        for (QObject* parent = object; parent && !matchesScope;
             parent = parent->parent()) {
            matchesScope = parent->objectName() == scopeObjectName;
        }
        const bool matchesClass =
                className.isEmpty() || object->inherits(className.constData());
        if (!matchesScope || !matchesClass) {
            it = matches.erase(it);
        } else {
            ++it;
        }
    }

    if (matches.isEmpty()) {
        *error = "widget not found";
        return nullptr;
    }
    if (matches.size() > 1) {
        *error = "Object name is ambiguous; provide scopeObjectName or "
                 "className";
        return nullptr;
    }
    return matches.front();
}

bool EmulatorTestServer::openPane(const QString& pane, QString* error) {
    const QString name = pane.trimmed().toLower();
    if (name == "scene") {
        LeftToolWindow* leftToolWindow = m_pEmulatorWindow->leftToolWindow();
        if (!leftToolWindow) {
            *error = "left tool window unavailable";
            return false;
        }
        leftToolWindow->on_scence_button_clicked();
        SceneContainer* scene = findSceneContainer();
        if (!scene) {
            *error = "scene container unavailable";
            return false;
        }
        scene->show();
        scene->raise();
        scene->activateWindow();
        return true;
    }

    ExtendedWindowPane target = PANE_IDX_UNKNOWN;
    if (name == "advanced") {
        target = PANE_IDX_ADVANCED_SETTINGS;
    } else if (name == "debugging" || name == "debug") {
        target = PANE_IDX_SETTINGS;
    } else if (name == "experimental") {
        target = PANE_IDX_EXPERIMENTAL;
    } else if (name == "battery") {
        target = PANE_IDX_BATTERY;
    } else if (name == "record" || name == "recording") {
        target = PANE_IDX_RECORD;
    } else if (name == "bugreport") {
        target = PANE_IDX_BUGREPORT;
    } else if (name == "camera") {
        target = PANE_IDX_CAMERA;
    }

    if (target == PANE_IDX_UNKNOWN) {
        *error = "unknown pane";
        return false;
    }
    if (target == PANE_IDX_CAMERA) {
        m_pEmulatorWindow->toolWindow()->showExtendedWindow(target);
    } else {
        m_pEmulatorWindow->picoExtendedWindow()->showPane(target);
    }
    return true;
}

bool EmulatorTestServer::closePane(const QString& pane, QString* error) {
    const QString name = pane.trimmed().toLower();
    if (name != "camera") {
        *error = "unknown pane";
        return false;
    }

    m_pEmulatorWindow->toolWindow()->hideExtendedWindow();
    return true;
}

bool EmulatorTestServer::guestPointerActionActive() const {
    return mGuestTapStage == GuestTapStage::Aiming ||
           mGuestTapStage == GuestTapStage::Aimed ||
           mGuestTapStage == GuestTapStage::Pressed ||
           mGuestTapStage == GuestTapStage::Dragging ||
           mGuestTapStage == GuestTapStage::HoldingAfterMove;
}

bool EmulatorTestServer::guestPointerPressed() const {
    return mGuestTapStage == GuestTapStage::Pressed ||
           mGuestTapStage == GuestTapStage::Dragging ||
           mGuestTapStage == GuestTapStage::HoldingAfterMove;
}

QJsonObject EmulatorTestServer::sceneState() const {
    const int sceneIndex = m_pCmdHandle ? m_pCmdHandle->sceneState() : -1;
    QJsonObject data;
    data.insert("currentScene", sceneIndex);
    data.insert("currentName",
                m_pCmdHandle
                        ? m_pCmdHandle->sceneNameForCode(sceneIndex)
                        : QString());
    data.insert("guestAcknowledged", false);
    return data;
}

QJsonObject EmulatorTestServer::setScene(const QJsonObject& request) {
    if (guestPointerActionActive() || syntheticHandInputActive()) {
        return errorResponse(
                request, "cannot change scene while an input action is active");
    }
    if (!m_pCmdHandle) {
        return errorResponse(request, "scene control unavailable");
    }
    if (mCustomSceneRequestPending) {
        return errorResponse(
                request, "custom scene operation already in progress");
    }

    const QJsonValue sceneValue = request.value("scene");
    if (!sceneValue.isString()) {
        return errorResponse(request, "scene must be a string");
    }
    const QString scene = sceneValue.toString();
    if (scene == QStringLiteral("custom")) {
        const QJsonValue imagePathValue = request.value("imagePath");
        if (!imagePathValue.isString() ||
            imagePathValue.toString().trimmed().isEmpty()) {
            return errorResponse(
                    request,
                    "imagePath must be a non-empty string for custom scene");
        }

        const QString imagePath = imagePathValue.toString();
        QString errorMessage;
        mCustomSceneRequestPending = true;
        if (!m_pCmdHandle->setCustomScene(imagePath, &errorMessage)) {
            mCustomSceneRequestPending = false;
            return errorResponse(
                    request, errorMessage.isEmpty()
                                     ? QStringLiteral("custom scene operation failed")
                                     : errorMessage);
        }

        QJsonObject data;
        data.insert("accepted", true);
        data.insert("scene", scene);
        data.insert("imagePath", imagePath);
        data.insert("sceneIndex", -1);
        data.insert("pending", true);
        data.insert("guestAcknowledged", false);
        return successResponse(request, data);
    }

    if (request.contains("imagePath")) {
        return errorResponse(
                request, "imagePath is only valid when scene is custom");
    }
    const int sceneIndex = m_pCmdHandle->sceneCodeForName(scene);
    if (sceneIndex < 0) {
        return errorResponse(
                request,
                "scene must be bedroom_day, bedroom_night, livingroom_day, "
                "livingroom_night, museum_day, or museum_night");
    }

    if (!m_pCmdHandle->switchEmulatorScene(sceneIndex)) {
        return errorResponse(request, "scene operation failed");
    }
    QJsonObject data;
    data.insert("accepted", true);
    data.insert("scene", scene);
    data.insert("sceneIndex", sceneIndex);
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
}

QJsonObject EmulatorTestServer::graphicsLevelState() {
    const auto [levelIndex, levelName] =
            m_pCmdHandle->graphicsLevelState();
    QJsonObject data;
    data.insert("levelIndex", levelIndex);
    data.insert("level", QString::fromStdString(levelName));
    return data;
}

QJsonObject EmulatorTestServer::setGraphicsLevel(const QJsonObject& request) {
    if (!m_pCmdHandle) {
        return errorResponse(request, "advanced settings control unavailable");
    }
    if (mCloseRequested) {
        return errorResponse(request, "emulator close already requested");
    }

    const QJsonValue levelValue = request.value("level");
    if (!levelValue.isString()) {
        return errorResponse(request, "level must be a string");
    }

    const QString levelName = levelValue.toString().trimmed().toLower();
    int levelIndex = -1;
    if (levelName == "low") {
        levelIndex = 0;
    } else if (levelName == "medium") {
        levelIndex = 1;
    } else if (levelName == "high") {
        levelIndex = 2;
    } else {
        return errorResponse(request, "level must be low, medium, or high");
    }

    const bool restartRequired =
            m_pCmdHandle->applyGraphicsLevel(levelIndex);

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("level", levelName);
    data.insert("levelIndex", levelIndex);
    data.insert("restartRequired", restartRequired);
    return successResponse(request, data);
}

void EmulatorTestServer::advanceGuestActionId() {
    if (mGuestTapActionId >= kMaxGuestTapActionId) {
        mGuestTapActionId = 1;
        mGuestTapHistory.clear();
        mGuestTapHistoryOrder.clear();
        return;
    }
    ++mGuestTapActionId;
}

QJsonObject EmulatorTestServer::setInteractionMode(const QJsonObject& request) {
    if (guestPointerActionActive() || syntheticHandInputActive()) {
        return errorResponse(
                request, "cannot change mode while an input action is active");
    }
    BottomToolWindow* bottomToolWindow =
            m_pEmulatorWindow ? m_pEmulatorWindow->bottomToolWindow() : nullptr;
    if (!m_pCmdHandle || !bottomToolWindow) {
        return errorResponse(request, "interaction mode control unavailable");
    }

    const QString mode = request.value("mode").toString();
    int requestedMode = -1;
    TrackingMode expectedTrackingMode = TrackingMode::UNKNOWN;
    int expectedHand = -1;
    if (mode == "controller_left") {
        requestedMode = static_cast<int>(
                BottomToolWindow::TrackingMode::kLeftController);
        expectedTrackingMode = TrackingMode::CONTROLLER_TRACKING;
        expectedHand = static_cast<int>(EmuHand::LEFT_HAND);
    } else if (mode == "controller_right") {
        requestedMode = static_cast<int>(
                BottomToolWindow::TrackingMode::kRightController);
        expectedTrackingMode = TrackingMode::CONTROLLER_TRACKING;
        expectedHand = static_cast<int>(EmuHand::RIGHT_HAND);
    } else if (mode == "eye_hand") {
        requestedMode =
                static_cast<int>(BottomToolWindow::TrackingMode::kEyeGesture);
        expectedTrackingMode = TrackingMode::EYE_HAND_TRACKING;
    } else {
        return errorResponse(
                request,
                "mode must be controller_left, controller_right, or eye_hand");
    }

    bottomToolWindow->switchTrackingMode(requestedMode);
    if (m_pCmdHandle->trackingMode() != expectedTrackingMode ||
        (expectedHand >= 0 &&
         static_cast<int>(m_pCmdHandle->onlineHand()) != expectedHand)) {
        return errorResponse(request, "failed to apply interaction mode");
    }

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("mode", mode);
    data.insert("trackingMode", static_cast<int>(m_pCmdHandle->trackingMode()));
    data.insert("trackingModeName",
                trackingModeName(m_pCmdHandle->trackingMode()));
    data.insert("onlineHand", static_cast<int>(m_pCmdHandle->onlineHand()));
    data.insert("guestAcknowledged", false);
    return successResponse(request, data);
}

QJsonObject EmulatorTestServer::guestTapState() const {
    QString state;
    switch (mGuestTapStage) {
        case GuestTapStage::Idle:
            state = "idle";
            break;
        case GuestTapStage::Aiming:
            state = "aiming";
            break;
        case GuestTapStage::Aimed:
            state = "aimed";
            break;
        case GuestTapStage::Pressed:
            state = "pressed";
            break;
        case GuestTapStage::Dragging:
            state = "dragging";
            break;
        case GuestTapStage::HoldingAfterMove:
            state = "holding_after_move";
            break;
        case GuestTapStage::Completed:
            state = "completed";
            break;
        case GuestTapStage::Failed:
            state = "failed";
            break;
    }

    QJsonObject normalized;
    normalized.insert("x", mGuestTapNormalizedX);
    normalized.insert("y", mGuestTapNormalizedY);

    QJsonObject logical;
    logical.insert("x", mGuestTapPosition.x());
    logical.insert("y", mGuestTapPosition.y());

    QJsonObject viewport;
    viewport.insert("width", mGuestTapWindowSize.width());
    viewport.insert("height", mGuestTapWindowSize.height());

    QJsonObject data;
    data.insert("actionId", static_cast<double>(mGuestTapActionId));
    data.insert("state", state);
    data.insert("active", guestPointerActionActive());
    data.insert("type", mGuestActionType);
    data.insert("source", mGuestTapSource);
    data.insert("hand", mGuestTapHand);
    data.insert("coordinateSpace", "normalized");
    data.insert("normalized", normalized);
    data.insert("logical", logical);
    data.insert("viewport", viewport);
    data.insert("dispatchScope", "host");
    data.insert("guestResultAvailable", false);
    if (mGuestActionType == "drag") {
        const qint64 elapsedMs =
                mGuestDragClock.isValid()
                        ? std::min<qint64>(mGuestDragClock.elapsed(),
                                           mGuestDragTotalDurationMs)
                        : 0;
        data.insert("pathPoints", mGuestDragPath.size());
        data.insert("dragDurationMs", mGuestDragTotalDurationMs);
        data.insert("holdBeforeMoveMs", mGuestDragHoldBeforeMoveMs);
        data.insert("holdAfterMoveMs", mGuestDragHoldAfterMoveMs);
        data.insert("dragElapsedMs", static_cast<double>(elapsedMs));
    } else {
        data.insert("holdMs", mGuestTapHoldMs);
    }
    if (!mGuestTapError.isEmpty()) {
        data.insert("error", mGuestTapError);
    }
    return data;
}

void EmulatorTestServer::rememberGuestTapResult() {
    if (mGuestTapActionId == 0 || (mGuestTapStage != GuestTapStage::Completed &&
                                   mGuestTapStage != GuestTapStage::Failed)) {
        return;
    }

    if (!mGuestTapHistory.contains(mGuestTapActionId)) {
        mGuestTapHistoryOrder.append(mGuestTapActionId);
    }
    mGuestTapHistory.insert(mGuestTapActionId, guestTapState());
    while (mGuestTapHistoryOrder.size() > kGuestTapHistoryCapacity) {
        const quint64 expiredActionId = mGuestTapHistoryOrder.takeFirst();
        mGuestTapHistory.remove(expiredActionId);
    }
}

bool EmulatorTestServer::validateGuestTapMode(QString* error) const {
    if (!m_pEmulatorWindow || !m_pCmdHandle ||
        !m_pEmulatorWindow->isVisible() || m_pEmulatorWindow->isMinimized()) {
        *error = "guest viewport is not visible";
        return false;
    }
    if (m_pEmulatorWindow->size() != mGuestTapWindowSize) {
        *error = "guest viewport changed during tap";
        return false;
    }

    PicoHMDSimulator* hmdSimulator = m_pCmdHandle->hmdSimulator();
    if (!hmdSimulator) {
        *error = "HMD simulator unavailable";
        return false;
    }

    if (mGuestTapSource == "controller") {
        if (!m_pCmdHandle->controllerSimulator()) {
            *error = "controller simulator unavailable";
            return false;
        }
        if (m_pCmdHandle->trackingMode() != TrackingMode::CONTROLLER_TRACKING) {
            *error = "controller tracking mode is not active";
            return false;
        }
        if (static_cast<int>(m_pCmdHandle->onlineHand()) !=
            mGuestTapHandValue) {
            *error = "active controller hand does not match request";
            return false;
        }
        const OperationMode expectedMode =
                mGuestTapHandValue == static_cast<int>(EmuHand::LEFT_HAND)
                        ? OperationMode::LEFT_CONTROLLER
                        : OperationMode::RIGHT_CONTROLLER;
        if (hmdSimulator->currentOperationMode() != expectedMode) {
            *error = "controller operation mode does not match request";
            return false;
        }
        return true;
    }

    if (mGuestTapSource == "eye_hand") {
        if (!m_pCmdHandle->eyeHandSimulator()) {
            *error = "eye-hand simulator unavailable";
            return false;
        }
        if (m_pCmdHandle->trackingMode() != TrackingMode::EYE_HAND_TRACKING) {
            *error = "eye-hand tracking mode is not active";
            return false;
        }
        if (!m_pCmdHandle->isControllerKeyOpen() &&
            static_cast<int>(m_pCmdHandle->onlineHand()) !=
                    mGuestTapHandValue) {
            *error = "active eye-hand does not match request";
            return false;
        }
        if (hmdSimulator->currentOperationMode() != OperationMode::EYE_HAND) {
            *error = "eye-hand operation mode is not active";
            return false;
        }
        return true;
    }

    *error = "unsupported guest tap source";
    return false;
}

bool EmulatorTestServer::dispatchGuestTapAim(QString* error) {
    if (mGuestTapSource == "controller") {
        PicoControllerSimulator* simulator =
                m_pCmdHandle->controllerSimulator();
        if (!simulator) {
            *error = "controller simulator unavailable";
            return false;
        }

        const QPointF position(mGuestTapPosition);
        QMouseEvent move(QEvent::MouseMove, position, position, position,
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier,
                         Qt::MouseEventNotSynthesized);
        simulator->handleQtMouseEvent(&move);
        return true;
    }

    PicoEyeHandSimulator* simulator = m_pCmdHandle->eyeHandSimulator();
    if (!simulator) {
        *error = "eye-hand simulator unavailable";
        return false;
    }
    simulator->onGazeRotation(mGuestTapPosition);
    return true;
}

bool EmulatorTestServer::dispatchGuestTapPress(QString* error) {
    if (mGuestTapSource == "controller") {
        PicoControllerSimulator* simulator =
                m_pCmdHandle->controllerSimulator();
        if (!simulator) {
            *error = "controller simulator unavailable";
            return false;
        }
        const QPointF position(mGuestTapPosition);
        QMouseEvent press(QEvent::MouseButtonPress, position, position,
                          position, Qt::LeftButton, Qt::LeftButton,
                          Qt::NoModifier, Qt::MouseEventNotSynthesized);
        simulator->handleQtMouseEvent(&press);
        return true;
    }

    PicoEyeHandSimulator* simulator = m_pCmdHandle->eyeHandSimulator();
    if (!simulator) {
        *error = "eye-hand simulator unavailable";
        return false;
    }
    simulator->onHandPinchGesture(mGuestTapPosition, true, mGuestTapHandValue);
    return true;
}

bool EmulatorTestServer::dispatchGuestDragMove(QString* error) {
    if (mGuestTapSource == "controller") {
        PicoControllerSimulator* simulator =
                m_pCmdHandle->controllerSimulator();
        if (!simulator) {
            *error = "controller simulator unavailable";
            return false;
        }
        const QPointF position(mGuestTapPosition);
        QMouseEvent move(QEvent::MouseMove, position, position, position,
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier,
                         Qt::MouseEventNotSynthesized);
        simulator->handleQtMouseEvent(&move);
        return true;
    }

    PicoEyeHandSimulator* simulator = m_pCmdHandle->eyeHandSimulator();
    if (!simulator) {
        *error = "eye-hand simulator unavailable";
        return false;
    }
    simulator->onHandPinchGesture(mGuestTapPosition, true, mGuestTapHandValue);
    return true;
}

bool EmulatorTestServer::updateGuestDragPosition(int elapsedMs,
                                                 QString* error) {
    if (mGuestDragPath.size() < 2 || mGuestDragSegmentIndex <= 0 ||
        mGuestDragSegmentIndex >= mGuestDragPath.size()) {
        *error = "guest drag path is invalid";
        return false;
    }

    while (mGuestDragSegmentIndex < mGuestDragPath.size() - 1 &&
           elapsedMs >= mGuestDragPath[mGuestDragSegmentIndex].atMs) {
        ++mGuestDragSegmentIndex;
    }

    const GuestDragPoint& previous = mGuestDragPath[mGuestDragSegmentIndex - 1];
    const GuestDragPoint& next = mGuestDragPath[mGuestDragSegmentIndex];
    const int segmentDuration = next.atMs - previous.atMs;
    const double progress =
            elapsedMs >= next.atMs
                    ? 1.0
                    : static_cast<double>(elapsedMs - previous.atMs) /
                              static_cast<double>(segmentDuration);
    mGuestTapNormalizedX = previous.x + (next.x - previous.x) * progress;
    mGuestTapNormalizedY = previous.y + (next.y - previous.y) * progress;
    mGuestTapPosition = QPoint(
            qRound(mGuestTapNormalizedX * (mGuestTapWindowSize.width() - 1)),
            qRound(mGuestTapNormalizedY * (mGuestTapWindowSize.height() - 1)));
    return dispatchGuestDragMove(error);
}

bool EmulatorTestServer::dispatchGuestTapRelease(QString* error) {
    if (mGuestTapSource == "controller") {
        PicoControllerSimulator* simulator =
                m_pCmdHandle->controllerSimulator();
        if (!simulator) {
            *error = "controller simulator unavailable";
            return false;
        }
        QString modeError;
        if (validateGuestTapMode(&modeError)) {
            const QPointF position(mGuestTapPosition);
            QMouseEvent release(QEvent::MouseButtonRelease, position, position,
                                position, Qt::LeftButton, Qt::NoButton,
                                Qt::NoModifier, Qt::MouseEventNotSynthesized);
            simulator->handleQtMouseEvent(&release);
        } else {
            simulator->forwardControllerKey(
                    mGuestTapHandValue,
                    static_cast<int>(HookkeyType::HOOKKEY_TRIGGER), 0);
        }
        return true;
    }

    PicoEyeHandSimulator* simulator = m_pCmdHandle->eyeHandSimulator();
    if (!simulator) {
        *error = "eye-hand simulator unavailable";
        return false;
    }
    simulator->onHandPinchGesture(mGuestTapPosition, false, mGuestTapHandValue);
    return true;
}

void EmulatorTestServer::failGuestTap(const QString& error) {
    if (mGuestTapTimer) {
        mGuestTapTimer->stop();
    }
    if (guestPointerPressed()) {
        QString releaseError;
        dispatchGuestTapRelease(&releaseError);
    }
    mGuestTapError = error;
    mGuestTapStage = GuestTapStage::Failed;
    rememberGuestTapResult();
}

void EmulatorTestServer::stopGuestTapForShutdown() {
    if (mGuestTapTimer) {
        mGuestTapTimer->stop();
    }
    if (guestPointerPressed()) {
        QString error;
        dispatchGuestTapRelease(&error);
    }
}

void EmulatorTestServer::advanceGuestTap() {
    QString error;
    if (mGuestTapStage == GuestTapStage::Aiming) {
        // Repeat after one simulator frame so a throttled first pose is
        // harmless.
        if (!validateGuestTapMode(&error) || !dispatchGuestTapAim(&error)) {
            failGuestTap(error);
            return;
        }
        mGuestTapStage = GuestTapStage::Aimed;
        mGuestTapTimer->start(kGuestTapAimIntervalMs);
        return;
    }

    if (mGuestTapStage == GuestTapStage::Aimed) {
        if (!validateGuestTapMode(&error) || !dispatchGuestTapPress(&error)) {
            failGuestTap(error);
            return;
        }
        mGuestTapStage = GuestTapStage::Pressed;
        mGuestTapTimer->start(mGuestActionType == "drag"
                                      ? mGuestDragHoldBeforeMoveMs
                                      : mGuestTapHoldMs);
        return;
    }

    if (mGuestTapStage == GuestTapStage::Pressed) {
        if (mGuestActionType == "drag") {
            mGuestDragSegmentIndex = 1;
            mGuestDragClock.start();
            mGuestTapStage = GuestTapStage::Dragging;
            mGuestTapTimer->start(std::min(kGuestDragFrameIntervalMs,
                                           mGuestDragPath[1].atMs));
            return;
        }
        if (!dispatchGuestTapRelease(&error)) {
            mGuestTapError = error;
            mGuestTapStage = GuestTapStage::Failed;
            rememberGuestTapResult();
            return;
        }
        mGuestTapStage = GuestTapStage::Completed;
        rememberGuestTapResult();
        return;
    }

    if (mGuestTapStage == GuestTapStage::Dragging) {
        if (!validateGuestTapMode(&error)) {
            failGuestTap(error);
            return;
        }

        const int elapsedMs =
                std::min<int>(static_cast<int>(mGuestDragClock.elapsed()),
                              mGuestDragTotalDurationMs);
        if (!updateGuestDragPosition(elapsedMs, &error)) {
            failGuestTap(error);
            return;
        }
        if (elapsedMs >= mGuestDragTotalDurationMs) {
            mGuestTapStage = GuestTapStage::HoldingAfterMove;
            mGuestTapTimer->start(mGuestDragHoldAfterMoveMs);
            return;
        }

        const int untilNextKeyframeMs =
                mGuestDragPath[mGuestDragSegmentIndex].atMs - elapsedMs;
        mGuestTapTimer->start(
                std::min(kGuestDragFrameIntervalMs, untilNextKeyframeMs));
        return;
    }

    if (mGuestTapStage == GuestTapStage::HoldingAfterMove) {
        if (!dispatchGuestTapRelease(&error)) {
            mGuestTapError = error;
            mGuestTapStage = GuestTapStage::Failed;
            rememberGuestTapResult();
            return;
        }
        mGuestTapStage = GuestTapStage::Completed;
        rememberGuestTapResult();
    }
}

QJsonObject EmulatorTestServer::startGuestTap(const QJsonObject& request) {
    if (guestPointerActionActive() || syntheticHandInputActive()) {
        return errorResponse(request, "another input action is active");
    }

    const QString source = request.value("source").toString();
    if (source != "controller" && source != "eye_hand") {
        return errorResponse(request, "source must be controller or eye_hand");
    }
    const QString hand = request.value("hand").toString();
    if (hand != "left" && hand != "right") {
        return errorResponse(request, "hand must be left or right");
    }
    const QString coordinateSpace =
            request.value("coordinateSpace").toString("normalized");
    if (coordinateSpace != "normalized") {
        return errorResponse(request, "coordinateSpace must be normalized");
    }

    const QJsonValue xValue = request.value("x");
    const QJsonValue yValue = request.value("y");
    if (!xValue.isDouble() || !yValue.isDouble()) {
        return errorResponse(request, "x and y must be numeric");
    }
    const double x = xValue.toDouble();
    const double y = yValue.toDouble();
    if (!std::isfinite(x) || !std::isfinite(y) || x < 0.0 || x > 1.0 ||
        y < 0.0 || y > 1.0) {
        return errorResponse(request, "x and y must be within [0, 1]");
    }

    int holdMs = kGuestTapDefaultHoldMs;
    QString error;
    if (!readBoundedInteger(request, "holdMs", kGuestTapDefaultHoldMs,
                            kGuestTapMinHoldMs, kGuestTapMaxHoldMs, &holdMs,
                            &error)) {
        return errorResponse(request, error);
    }

    const QSize windowSize =
            m_pEmulatorWindow ? m_pEmulatorWindow->size() : QSize();
    if (windowSize.width() < 2 || windowSize.height() < 2) {
        return errorResponse(request, "guest viewport size is invalid");
    }

    advanceGuestActionId();
    mGuestActionType = "tap";
    mGuestTapSource = source;
    mGuestTapHand = hand;
    mGuestTapError.clear();
    mGuestTapNormalizedX = x;
    mGuestTapNormalizedY = y;
    mGuestTapWindowSize = windowSize;
    mGuestTapPosition = QPoint(qRound(x * (windowSize.width() - 1)),
                               qRound(y * (windowSize.height() - 1)));
    mGuestTapHandValue = hand == "left" ? static_cast<int>(EmuHand::LEFT_HAND)
                                        : static_cast<int>(EmuHand::RIGHT_HAND);
    mGuestTapHoldMs = holdMs;
    mGuestDragPath.clear();
    mGuestDragClock.invalidate();
    mGuestDragHoldBeforeMoveMs = 0;
    mGuestDragHoldAfterMoveMs = 0;
    mGuestDragTotalDurationMs = 0;
    mGuestTapStage = GuestTapStage::Aiming;

    if (!validateGuestTapMode(&error) || !dispatchGuestTapAim(&error)) {
        failGuestTap(error);
        return errorResponse(request, error);
    }
    mGuestTapTimer->start(kGuestTapAimIntervalMs);

    QJsonObject data = guestTapState();
    data.insert("accepted", true);
    return successResponse(request, data);
}

QJsonObject EmulatorTestServer::startGuestDrag(const QJsonObject& request) {
    if (guestPointerActionActive() || syntheticHandInputActive()) {
        return errorResponse(request, "another input action is active");
    }

    const QString source = request.value("source").toString();
    if (source != "controller" && source != "eye_hand") {
        return errorResponse(request, "source must be controller or eye_hand");
    }
    const QString hand = request.value("hand").toString();
    if (hand != "left" && hand != "right") {
        return errorResponse(request, "hand must be left or right");
    }
    const QString coordinateSpace =
            request.value("coordinateSpace").toString("normalized");
    if (coordinateSpace != "normalized") {
        return errorResponse(request, "coordinateSpace must be normalized");
    }

    const QJsonValue pathValue = request.value("path");
    if (!pathValue.isArray()) {
        return errorResponse(request, "path must be an array");
    }
    const QJsonArray pathArray = pathValue.toArray();
    if (pathArray.size() < 2 || pathArray.size() > kGuestDragMaxPoints) {
        return errorResponse(
                request, QString("path must contain between 2 and %1 points")
                                 .arg(kGuestDragMaxPoints));
    }

    QVector<GuestDragPoint> path;
    path.reserve(pathArray.size());
    int previousAtMs = -1;
    for (const QJsonValue& pointValue : pathArray) {
        if (!pointValue.isObject()) {
            return errorResponse(request, "each path point must be an object");
        }
        const QJsonObject point = pointValue.toObject();
        const QJsonValue xValue = point.value("x");
        const QJsonValue yValue = point.value("y");
        const QJsonValue atValue = point.value("atMs");
        if (!xValue.isDouble() || !yValue.isDouble() || !atValue.isDouble()) {
            return errorResponse(request,
                                 "path point x, y, and atMs must be numeric");
        }

        const double x = xValue.toDouble();
        const double y = yValue.toDouble();
        const double atMsValue = atValue.toDouble();
        if (!std::isfinite(x) || !std::isfinite(y) || x < 0.0 || x > 1.0 ||
            y < 0.0 || y > 1.0) {
            return errorResponse(request,
                                 "path point x and y must be within [0, 1]");
        }
        if (!std::isfinite(atMsValue) || std::floor(atMsValue) != atMsValue ||
            atMsValue < 0.0 || atMsValue > kGuestDragMaxDurationMs) {
            return errorResponse(
                    request,
                    QString("path point atMs must be an integer within [0, %1]")
                            .arg(kGuestDragMaxDurationMs));
        }

        const int atMs = static_cast<int>(atMsValue);
        if ((path.isEmpty() && atMs != 0) ||
            (!path.isEmpty() && atMs <= previousAtMs)) {
            return errorResponse(
                    request, "path must start at atMs=0 and increase strictly");
        }
        path.append(GuestDragPoint{x, y, atMs});
        previousAtMs = atMs;
    }
    if (previousAtMs < kGuestDragMinDurationMs) {
        return errorResponse(request,
                             QString("drag duration must be at least %1 ms")
                                     .arg(kGuestDragMinDurationMs));
    }

    int holdBeforeMoveMs = kGuestTapDefaultHoldMs;
    int holdAfterMoveMs = kGuestTapDefaultHoldMs;
    QString error;
    if (!readBoundedInteger(request, "holdBeforeMoveMs", kGuestTapDefaultHoldMs,
                            kGuestTapMinHoldMs, kGuestTapMaxHoldMs,
                            &holdBeforeMoveMs, &error) ||
        !readBoundedInteger(request, "holdAfterMoveMs", kGuestTapDefaultHoldMs,
                            kGuestTapMinHoldMs, kGuestTapMaxHoldMs,
                            &holdAfterMoveMs, &error)) {
        return errorResponse(request, error);
    }

    const QSize windowSize =
            m_pEmulatorWindow ? m_pEmulatorWindow->size() : QSize();
    if (windowSize.width() < 2 || windowSize.height() < 2) {
        return errorResponse(request, "guest viewport size is invalid");
    }

    const GuestDragPoint& first = path.first();
    advanceGuestActionId();
    mGuestActionType = "drag";
    mGuestTapSource = source;
    mGuestTapHand = hand;
    mGuestTapError.clear();
    mGuestTapNormalizedX = first.x;
    mGuestTapNormalizedY = first.y;
    mGuestTapWindowSize = windowSize;
    mGuestTapPosition = QPoint(qRound(first.x * (windowSize.width() - 1)),
                               qRound(first.y * (windowSize.height() - 1)));
    mGuestTapHandValue = hand == "left" ? static_cast<int>(EmuHand::LEFT_HAND)
                                        : static_cast<int>(EmuHand::RIGHT_HAND);
    mGuestTapHoldMs = 0;
    mGuestDragPath = std::move(path);
    mGuestDragClock.invalidate();
    mGuestDragSegmentIndex = 1;
    mGuestDragHoldBeforeMoveMs = holdBeforeMoveMs;
    mGuestDragHoldAfterMoveMs = holdAfterMoveMs;
    mGuestDragTotalDurationMs = previousAtMs;
    mGuestTapStage = GuestTapStage::Aiming;

    if (!validateGuestTapMode(&error) || !dispatchGuestTapAim(&error)) {
        failGuestTap(error);
        return errorResponse(request, error);
    }
    mGuestTapTimer->start(kGuestTapAimIntervalMs);

    QJsonObject data = guestTapState();
    data.insert("accepted", true);
    return successResponse(request, data);
}

QJsonObject EmulatorTestServer::describeObject(QObject* object) const {
    QJsonObject result;
    result.insert("objectName", object->objectName());
    result.insert("className", object->metaObject()->className());

    QJsonObject properties;
    const QList<QByteArray> propertyNames = object->dynamicPropertyNames();
    for (const QByteArray& propertyName : propertyNames) {
        properties.insert(QString::fromUtf8(propertyName),
                          QJsonValue::fromVariant(
                                  object->property(propertyName.constData())));
    }
    result.insert("properties", properties);

    if (QWidget* widget = qobject_cast<QWidget*>(object)) {
        result.insert("visible", widget->isVisible());
        result.insert("enabled", widget->isEnabled());

        QJsonObject geometry;
        geometry.insert("x", widget->x());
        geometry.insert("y", widget->y());
        geometry.insert("width", widget->width());
        geometry.insert("height", widget->height());
        result.insert("geometry", geometry);
    }
    if (QAbstractButton* button = qobject_cast<QAbstractButton*>(object)) {
        result.insert("text", button->text());
        result.insert("checkable", button->isCheckable());
        result.insert("checked", button->isChecked());
    }
    if (QAbstractSlider* slider = qobject_cast<QAbstractSlider*>(object)) {
        result.insert("value", slider->value());
        result.insert("minimum", slider->minimum());
        result.insert("maximum", slider->maximum());
    }
    if (QComboBox* comboBox = qobject_cast<QComboBox*>(object)) {
        result.insert("currentIndex", comboBox->currentIndex());
        result.insert("currentText", comboBox->currentText());
        result.insert("count", comboBox->count());
    }
    if (QLineEdit* lineEdit = qobject_cast<QLineEdit*>(object)) {
        result.insert("text", lineEdit->text());
    }
    if (QLabel* label = qobject_cast<QLabel*>(object)) {
        const QPixmap pixmap = label->property("pixmap").value<QPixmap>();
        result.insert("text", label->text());
        result.insert("hasPixmap", !pixmap.isNull());
    }
    if (QStackedWidget* stackedWidget = qobject_cast<QStackedWidget*>(object)) {
        result.insert("currentIndex", stackedWidget->currentIndex());
        if (stackedWidget->currentWidget()) {
            result.insert("currentObjectName",
                          stackedWidget->currentWidget()->objectName());
        }
    }
    if (QAction* action = qobject_cast<QAction*>(object)) {
        result.insert("text", action->text());
        result.insert("visible", action->isVisible());
        result.insert("enabled", action->isEnabled());
        result.insert("checkable", action->isCheckable());
        result.insert("checked", action->isChecked());
    }
    return result;
}

QJsonObject EmulatorTestServer::handleRequest(const QJsonObject& request) {
    const int version = request.value("version").toInt(kProtocolVersion);
    if (version != kProtocolVersion) {
        return errorResponse(request, "Unsupported protocol version");
    }

    const QString operation = requestOperation(request);
    if (operation == "get_state" || operation == "get_status") {
        return successResponse(request, testState());
    }
    if (operation == "get_graphics_level") {
        return successResponse(request, graphicsLevelState());
    }
    if (operation == "get_scene") {
        return successResponse(request, sceneState());
    }
    if (operation == "get_hmd_pose") {
        return mHmdPoseControl->readPose(request);
    }
    if (operation == "get_hand_model_visibility") {
        return successResponse(request, m_pCmdHandle->handModelVisibilityState());
    }
    if (operation == "get_hmd_action") {
        return mHmdPoseControl->query(request, false);
    }
    if (operation == "get_hand_catalog") {
        return getHandCatalog(request);
    }
    if (operation == "project_hand_pose") {
        return projectHandPose(request);
    }
    if (operation == "hand_timeline/commit" && request.value("dryRun").toBool()) {
        return handTimelineCommit(request);
    }
    const bool recordingQuery = operation == "invoke_cmd" &&
            request.value("cmd").toString() == "TOOL_GET_RECORDING_STATE";
    if (!mAllowUiControl && operation != "get_widget" && operation != "query" &&
        !recordingQuery) {
        return errorResponse(
                request,
                "UI control disabled; set AEMU_TEST_SERVER_UI_CONTROL=1");
    }

    QString error;
    if (operation == "set_hand_model_visibility") {
        if (mCloseRequested) {
            return errorResponse(request, "emulator close already requested");
        }
        if (!m_pCmdHandle->setHandModelVisibilityMode(
                    request.value("mode").toString(), &error)) {
            return errorResponse(request, error);
        }
        return successResponse(request, m_pCmdHandle->handModelVisibilityState());
    }
    if (operation == "stop_hmd_action") {
        return mHmdPoseControl->query(request, true);
    }
    if (operation == "set_hmd_pose" || operation == "move_hmd") {
        if (mCloseRequested || guestPointerActionActive() ||
            syntheticHandInputActive() || mCustomSceneRequestPending) {
            return errorResponse(request, "HMD control unavailable during another input, scene or shutdown action");
        }
        return mHmdPoseControl->start(request, operation == "move_hmd");
    }
    const QSet<QString> hmdConflictingOperations{
            "open_pane", "close_pane", "click", "set_checked",
            "set_slider", "set_value", "set_combo", "set_current_index",
            "invoke_cmd", "set_scene", "set_graphics_level",
            "set_interaction_mode", "inject_guest_tap", "inject_guest_drag",
            "set_hand_gesture", "set_synthetic_hand_frame", "set_gaze",
            "release_gaze", "inject_hand_sequence", "inject_hand_trajectory",
            "run_hand_action", "hand_timeline/commit"};
    if (mHmdPoseControl->active() && !recordingQuery &&
        (hmdConflictingOperations.contains(operation) ||
         (operation == "run_probe" && request.value("action") != QJsonValue("status")))) {
        return errorResponse(request, "cannot change input or UI while an HMD action is active");
    }
    if (syntheticHandInputActive() && !recordingQuery &&
        (operation == "open_pane" || operation == "close_pane" ||
         operation == "click" || operation == "set_checked" ||
         operation == "set_slider" || operation == "set_value" ||
         operation == "set_combo" || operation == "set_current_index" ||
         operation == "invoke_cmd")) {
        return errorResponse(
                request, "cannot change UI while synthetic input is active");
    }
    if (operation == "open_pane") {
        if (!openPane(request.value("pane").toString(), &error)) {
            return errorResponse(request, error);
        }
        QJsonObject data;
        data.insert("accepted", true);
        data.insert("pane", request.value("pane"));
        return successResponse(request, data);
    }
    if (operation == "close_pane") {
        if (!closePane(request.value("pane").toString(), &error)) {
            return errorResponse(request, error);
        }
        QJsonObject data;
        data.insert("accepted", true);
        data.insert("pane", request.value("pane"));
        return successResponse(request, data);
    }
    if (operation == "close_emulator") {
        ToolWindow* toolWindow = m_pEmulatorWindow->toolWindow();
        if (!toolWindow || !toolWindow->isEnabled()) {
            return errorResponse(request, "tool window unavailable");
        }
        if (mCloseRequested) {
            return errorResponse(request, "emulator close already requested");
        }
        mHmdPoseControl->shutdown();
#if ENABLE_HANDTRACKING
        if (mSyntheticHandInput) {
            mSyntheticHandInput->stop();
        }
#endif
        QJsonObject data;
        data.insert("accepted", true);
        data.insert("target", "native_window_close");
        return successResponse(request, data);
    }
    if (operation == "run_probe") {
        return handleProbe(request);
    }
    if (operation == "set_hand_gesture") {
        return setHandGesture(request);
    }
    if (operation == "set_synthetic_hand_frame") {
        return setSyntheticHandFrame(request);
    }
    if (operation == "hand_timeline/create") {
        return handTimelineCreate(request);
    }
    if (operation == "hand_timeline/append") {
        return handTimelineAppend(request);
    }
    if (operation == "hand_timeline/commit") {
        return handTimelineCommit(request);
    }
    if (operation == "hand_timeline/discard") {
        return handTimelineDiscard(request);
    }
    if (operation == "hand_pose/put") {
        return handPosePut(request);
    }
    if (operation == "hand_pose/get") {
        return handPoseGet(request);
    }
    if (operation == "hand_pose/list") {
        return handPoseList(request);
    }
    if (operation == "hand_pose/delete") {
        return handPoseDelete(request);
    }
    if (operation == "set_gaze") {
        return setGaze(request);
    }
    if (operation == "release_gaze") {
        return releaseGaze(request);
    }
    if (operation == "inject_hand_sequence") {
        return startHandSequence(request);
    }
    if (operation == "inject_hand_trajectory") {
        return startHandTrajectory(request);
    }
    if (operation == "get_hand_action") {
        return getHandAction(request);
    }
    if (operation == "stop_hand_action") {
        return stopHandAction(request);
    }
    if (operation == "run_hand_action") {
        return runHandAction(request);
    }
    if (operation == "set_scene") {
        return setScene(request);
    }
    if (operation == "set_graphics_level") {
        return setGraphicsLevel(request);
    }
    if (operation == "set_interaction_mode") {
        return setInteractionMode(request);
    }
    if (operation == "inject_guest_tap") {
        return startGuestTap(request);
    }
    if (operation == "inject_guest_drag") {
        return startGuestDrag(request);
    }
    if (operation == "get_input_action") {
        const QJsonValue actionId = request.value("actionId");
        if (actionId.isUndefined()) {
            return successResponse(request, guestTapState());
        }

        const double requestedActionId = actionId.toDouble(-1.0);
        if (!actionId.isDouble() || !std::isfinite(requestedActionId) ||
            std::floor(requestedActionId) != requestedActionId ||
            requestedActionId < 1.0 ||
            requestedActionId > static_cast<double>(kMaxGuestTapActionId)) {
            return errorResponse(request, "unknown actionId");
        }

        const quint64 parsedActionId = static_cast<quint64>(requestedActionId);
        if (parsedActionId == mGuestTapActionId) {
            return successResponse(request, guestTapState());
        }
        const auto history = mGuestTapHistory.constFind(parsedActionId);
        if (history == mGuestTapHistory.cend()) {
            return errorResponse(request, "unknown actionId");
        }
        return successResponse(request, history.value());
    }
    if (operation == "invoke_cmd") {
        QJsonObject data;
        if (!m_pCmdHandle->handleTestServerCommand(
                    request.value("cmd").toString(), request.value("extra"), data, &error)) {
            QJsonObject response = errorResponse(request, error);
            if (!data.isEmpty()) {
                response.insert("data", data);
                response.insert("result", data);
            }
            return response;
        }
        return successResponse(request, data);
    }

    QObject* object = findObject(request, &error);
    if (!object) {
        return errorResponse(request, error);
    }

    if (operation == "get_widget" || operation == "query") {
        return successResponse(request, describeObject(object));
    }

    if (QWidget* widget = qobject_cast<QWidget*>(object)) {
        if (!widget->isVisible() || !widget->isEnabled()) {
            return errorResponse(request, "Widget is not visible and enabled");
        }
    }
    if (QAction* qtAction = qobject_cast<QAction*>(object)) {
        if (!qtAction->isVisible() || !qtAction->isEnabled()) {
            return errorResponse(request, "Action is not visible and enabled");
        }
    }

    if (operation == "click") {
        QAction* qtAction = qobject_cast<QAction*>(object);
        if (qtAction) {
            qtAction->trigger();
        }
        QAbstractButton* button = qobject_cast<QAbstractButton*>(object);
        if (button) {
            button->click();
        }
        if (!button && !qtAction) {
            QWidget* widget = qobject_cast<QWidget*>(object);
            if (!widget) {
                return errorResponse(request, "Object is not clickable");
            }
            sendWidgetClick(widget);
        }
    } else if (operation == "set_checked") {
        QJsonValue checkedValue = request.value("checked");
        if (checkedValue.isUndefined()) {
            checkedValue = request.value("value");
        }
        if (!checkedValue.isBool()) {
            return errorResponse(request, "checked must be boolean");
        }
        const bool checked = checkedValue.toBool();
        if (QAbstractButton* button = qobject_cast<QAbstractButton*>(object)) {
            if (!button->isCheckable()) {
                return errorResponse(request, "Button is not checkable");
            }
            button->setChecked(checked);
        } else if (QAction* qtAction = qobject_cast<QAction*>(object)) {
            if (!qtAction->isCheckable()) {
                return errorResponse(request, "Action is not checkable");
            }
            qtAction->setChecked(checked);
        } else {
            return errorResponse(request, "Object is not checkable");
        }
    } else if (operation == "set_slider" || operation == "set_value") {
        QAbstractSlider* slider = qobject_cast<QAbstractSlider*>(object);
        if (!slider || !request.value("value").isDouble()) {
            return errorResponse(request,
                                 "Slider and numeric value are required");
        }
        slider->setValue(request.value("value").toInt());
    } else if (operation == "set_combo" || operation == "set_current_index") {
        QComboBox* comboBox = qobject_cast<QComboBox*>(object);
        if (!comboBox) {
            return errorResponse(request, "Object is not a combo box");
        }
        int index = -1;
        if (request.value("index").isDouble()) {
            index = request.value("index").toInt();
        } else if (request.value("text").isString()) {
            index = comboBox->findText(request.value("text").toString());
        } else if (request.value("value").isDouble()) {
            index = request.value("value").toInt();
        }
        if (index < 0 || index >= comboBox->count()) {
            return errorResponse(request, "Combo box index is out of range");
        }
        comboBox->setCurrentIndex(index);
    } else {
        return errorResponse(request, "unsupported op");
    }

    QJsonObject data;
    data.insert("accepted", true);
    data.insert("widget", describeObject(object));
    return successResponse(request, data);
}

bool EmulatorTestServer::stopAudioOutputCapture(bool timedOut) {
    if (mAudioCaptureTimer) {
        mAudioCaptureTimer->stop();
    }
    if (timedOut && mAudioOutputCapturer) {
        mAudioCaptureTimedOut = true;
    }
    if (!mAudioOutputCapturer || !mAudioCaptureEngine) {
        return true;
    }

    mAudioOutputCapturer->setAccepting(false);
    if (mAudioCaptureEngine->stop(mAudioOutputCapturer.get()) != 0) {
        return false;
    }

    mAudioCaptureEngine = nullptr;
    return true;
}

void EmulatorTestServer::onAudioOutputCaptureTimeout() {
    if (!stopAudioOutputCapture(true)) {
        qWarning() << "Failed to stop timed-out test server audio capture";
    }
}

QJsonObject EmulatorTestServer::handleAudioOutputProbe(
        const QJsonObject& request,
        const QString& action) {
    if (action == "start") {
        if (mAudioCaptureEngine) {
            return errorResponse(request,
                                 "audio output capture already active");
        }

        int timeoutMs = kAudioCaptureDefaultTimeoutMs;
        const QJsonValue timeoutValue = request.value("maxDurationMs");
        if (!timeoutValue.isUndefined()) {
            if (!timeoutValue.isDouble()) {
                return errorResponse(request, "maxDurationMs must be numeric");
            }
            timeoutMs = timeoutValue.toInt();
        }
        if (timeoutMs < kAudioCaptureMinTimeoutMs ||
            timeoutMs > kAudioCaptureMaxTimeoutMs) {
            return errorResponse(
                    request, QString("maxDurationMs must be between %1 and %2")
                                     .arg(kAudioCaptureMinTimeoutMs)
                                     .arg(kAudioCaptureMaxTimeoutMs));
        }

        mAudioOutputCapturer.reset();
        mAudioCaptureTimedOut = false;
        mAudioCaptureEngine = android::emulation::AudioCaptureEngine::get();
        if (!mAudioCaptureEngine) {
            return errorResponse(request,
                                 "audio output capture engine unavailable");
        }

        mAudioOutputCapturer = std::make_unique<AudioOutputProbeCapturer>();
        mAudioOutputCapturer->setAccepting(true);
        if (mAudioCaptureEngine->start(mAudioOutputCapturer.get()) != 0) {
            mAudioOutputCapturer->setAccepting(false);
            mAudioOutputCapturer.reset();
            mAudioCaptureEngine = nullptr;
            return errorResponse(request,
                                 "failed to start audio output capture");
        }
        mAudioCaptureTimer->start(timeoutMs);

        QJsonObject data = mAudioOutputCapturer->metrics(mAudioCaptureTimedOut);
        data.insert("accepted", true);
        data.insert("action", action);
        data.insert("maxDurationMs", timeoutMs);
        return successResponse(request, data);
    }

    if (action == "status") {
        if (!mAudioOutputCapturer) {
            QJsonObject data;
            data.insert("running", false);
            data.insert("available", false);
            data.insert("timedOut", false);
            return successResponse(request, data);
        }
        QJsonObject data = mAudioOutputCapturer->metrics(mAudioCaptureTimedOut);
        data.insert("available", true);
        return successResponse(request, data);
    }

    if (action == "stop") {
        if (!mAudioOutputCapturer) {
            return errorResponse(request, "audio output capture not started");
        }
        if (!stopAudioOutputCapture(false)) {
            return errorResponse(request,
                                 "failed to stop audio output capture");
        }

        QJsonObject data = mAudioOutputCapturer->metrics(mAudioCaptureTimedOut);
        data.insert("accepted", true);
        data.insert("action", action);
        mAudioOutputCapturer.reset();
        mAudioCaptureTimedOut = false;
        return successResponse(request, data);
    }

    return errorResponse(
            request,
            "audio_output_metrics_v1 action must be start, status, or stop");
}

QJsonObject EmulatorTestServer::handleProbe(const QJsonObject& request) {
    const QString capability = request.value("capability").toString();
    const QString action = request.value("action").toString();
    if (capability.isEmpty() || action.isEmpty()) {
        return errorResponse(request, "capability and action are required");
    }

    if (capability == "language_state_v1" && action == "sample") {
        const QJsonObject language = languageState();
        if (language.value("locale").toString().isEmpty()) {
            return errorResponse(request, "language state is unavailable");
        }
        return successResponse(request, language);
    }

    if (capability == "audio_output_metrics_v1") {
        return handleAudioOutputProbe(request, action);
    }

    if (capability == "guest_audio_config_ack_v1" && action == "sample") {
        const QJsonValue expectedValue = request.value("expected");
        if (!expectedValue.isBool()) {
            return errorResponse(request, "expected must be boolean");
        }
        const bool expected = expectedValue.toBool();
        QJsonObject widgetRequest{
                {"target", "audioCheckBox"},
                {"scopeObjectName", "pageDebugging"},
        };
        QString error;
        QAbstractButton* audioCheckBox = qobject_cast<QAbstractButton*>(
                findObject(widgetRequest, &error));
        if (!audioCheckBox) {
            return errorResponse(request, error.isEmpty()
                                                  ? "audio checkbox unavailable"
                                                  : error);
        }
        if (audioCheckBox->isChecked() != expected) {
            return errorResponse(
                    request, "requested audio state is not reflected in UI");
        }

        {
            // A fresh Guest response must overwrite this local-only sentinel.
            const QSignalBlocker blocker(audioCheckBox);
            audioCheckBox->setChecked(!expected);
        }

        QPointer<QAbstractButton> guardedCheckBox(audioCheckBox);
        QEventLoop loop;
        QTimer requestTimer;
        bool acknowledged = false;
        const auto requestGuestState = []() {
            const HostCommand hostCommand{
                    HostCommandType::GET_SYSTEM_PROP_CONFIG,
                    0,
            };
            getConsoleAgents()->picopipe->sendGuestPicoemuContents(
                    "emuqtcommand",
                    reinterpret_cast<const uint8_t*>(&hostCommand),
                    sizeof(hostCommand));
        };
        connect(&requestTimer, &QTimer::timeout, &loop, [&]() {
            if (!guardedCheckBox) {
                loop.quit();
                return;
            }
            if (guardedCheckBox->isChecked() == expected) {
                acknowledged = true;
                loop.quit();
                return;
            }
            requestGuestState();
        });
        QTimer::singleShot(kGuestStateProbeTimeoutMs, &loop, &QEventLoop::quit);
        requestTimer.start(kGuestStateRequestIntervalMs);
        requestGuestState();
        loop.exec();

        if (!guardedCheckBox) {
            return errorResponse(request, "audio checkbox was destroyed");
        }
        if (!acknowledged && guardedCheckBox->isChecked() == expected) {
            acknowledged = true;
        }
        if (!acknowledged) {
            const QSignalBlocker blocker(guardedCheckBox);
            guardedCheckBox->setChecked(expected);
            return errorResponse(
                    request, "Guest did not acknowledge audio config state");
        }

        QJsonObject data;
        data.insert("requested", expected);
        data.insert("effective", guardedCheckBox->isChecked());
        data.insert("acknowledged", true);
        data.insert("scope", "guest_config_ack");
        data.insert("renderingVerified", false);
        return successResponse(request, data);
    }

    return errorResponse(
            request,
            QString("unsupported probe: %1/%2").arg(capability, action));
}
