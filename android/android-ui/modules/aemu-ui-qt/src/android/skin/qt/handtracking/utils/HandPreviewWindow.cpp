#include "android/skin/qt/handtracking/utils/HandPreviewWindow.h"

#include "android/skin/qt/emulator-qt-window.h"
#include "android/skin/qt/handtracking/HandAlgWire.h"
#include "android/skin/qt/handtracking/HandRuntimeConfig.h"

#include <new>
#include <vector>

#include <QCloseEvent>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

namespace {

constexpr int kPreviewModeShowWhenDetected = 0;
constexpr int kPreviewModeAlwaysShow = 1;
constexpr int kPreviewModeNeverShow = 2;
constexpr int kPreviewHideDelayMs = 1500;

}  // namespace

HandPreviewWindow::HandPreviewWindow()
    : QWidget(nullptr, Qt::Window | Qt::WindowStaysOnTopHint |
                           Qt::WindowCloseButtonHint | Qt::WindowTitleHint),
      mMode(kPreviewModeShowWhenDetected) {
    setAttribute(Qt::WA_DeleteOnClose, false);
    setWindowTitle(QStringLiteral("Hand Tracking Preview"));
    resize(480, 360);

    auto* rootLayout = new (std::nothrow) QVBoxLayout(this);
    if (!rootLayout) {
        derror("[HandPreview] failed to allocate root layout");
        return;
    }
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* topBar = new (std::nothrow) QWidget(this);
    if (!topBar) {
        derror("[HandPreview] failed to allocate top bar");
        return;
    }
    topBar->setFixedHeight(36);
    topBar->setStyleSheet(
            "background-color: #2a2a2a; border-bottom: 1px solid #3a3a3a;");
    auto* topLayout = new (std::nothrow) QHBoxLayout(topBar);
    if (!topLayout) {
        derror("[HandPreview] failed to allocate top layout");
        return;
    }
    topLayout->setContentsMargins(12, 0, 12, 0);

    mHandLabel = new (std::nothrow) QLabel(QStringLiteral("No Hand"), topBar);
    if (!mHandLabel) {
        derror("[HandPreview] failed to allocate hand label");
        return;
    }
    mHandLabel->setStyleSheet(
            "color: rgba(255, 255, 255, 0.9); font-size: 13px; font-weight: 600;");
    topLayout->addWidget(mHandLabel);
    topLayout->addStretch();

    mPinchLabel = new (std::nothrow) QLabel(QStringLiteral("Pinch: Inactive"), topBar);
    if (!mPinchLabel) {
        derror("[HandPreview] failed to allocate pinch label");
        return;
    }
    mPinchLabel->setStyleSheet(
            "color: rgba(255, 255, 255, 0.6); font-size: 12px; font-weight: 500;");
    topLayout->addWidget(mPinchLabel);

    rootLayout->addWidget(topBar);
    rootLayout->addStretch();

    mHideTimer = new (std::nothrow) QTimer(this);
    if (!mHideTimer) {
        derror("[HandPreview] failed to allocate hide timer");
        return;
    }
    mHideTimer->setSingleShot(true);
    connect(mHideTimer, &QTimer::timeout, this, [this]() {
        if (mMode == kPreviewModeShowWhenDetected) {
            hide();
        }
    });
}

void HandPreviewWindow::repositionRelativeToEmulator() {
    auto* emulator = EmulatorQtWindow::getInstance();
    if (!emulator) {
        dinfo("[HandPreview] reposition: emulator is null");
        return;
    }

    QRect emulatorGeo = emulator->geometry();
    if (emulatorGeo.width() <= 0 || emulatorGeo.height() <= 0) {
        dinfo("[HandPreview] reposition: emulator size invalid (%dx%d)",
              emulatorGeo.width(), emulatorGeo.height());
        return;
    }

    const int previewWidth = 480;
    const int previewHeight = 360;
    const int spacing = 16;

    QScreen* screen = emulator->screen();
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return;
    }

    struct Position {
        int x;
        int y;
    };

    const QRect screenGeo = screen->availableGeometry();
    const int rightX = emulatorGeo.right() + spacing;
    const int leftX = emulatorGeo.left() - previewWidth - spacing;
    const int topY = emulatorGeo.top() - previewHeight - spacing;
    const int bottomY = emulatorGeo.bottom() + spacing;

    const std::vector<Position> candidates = {
            {rightX, emulatorGeo.top()},
            {leftX, emulatorGeo.top()},
            {emulatorGeo.left(), bottomY},
            {rightX, emulatorGeo.bottom() - previewHeight},
            {leftX, emulatorGeo.bottom() - previewHeight},
            {emulatorGeo.left(), topY},
    };

    for (const auto& pos : candidates) {
        const QRect testRect(pos.x, pos.y, previewWidth, previewHeight);
        if (screenGeo.contains(testRect) && !testRect.intersects(emulatorGeo)) {
            setGeometry(pos.x, pos.y, previewWidth, previewHeight);
            return;
        }
    }

    setGeometry(rightX, emulatorGeo.top(), previewWidth, previewHeight);
}

void HandPreviewWindow::setMode(int mode) {
    mMode = mode;
    if (mMode == kPreviewModeNeverShow) {
        hide();
    } else if (mMode == kPreviewModeAlwaysShow) {
        if (!isVisible()) {
            repositionRelativeToEmulator();
            show();
        }
    } else if (mMode == kPreviewModeShowWhenDetected) {
        if (!mHasHand && isVisible()) {
            hide();
        } else if (mHasHand && !isVisible()) {
            repositionRelativeToEmulator();
            show();
        }
    }
    update();
}

void HandPreviewWindow::updateData(const QImage& frame,
                                   const QVector<QVector3D>& landmarks,
                                   bool isRight,
                                   bool pinchActive,
                                   float pinchStrength,
                                   bool hasHand) {
    mFrame = frame;
    mLandmarks = landmarks;
    mIsRight = isRight;
    mPinchActive = pinchActive;
    mPinchStrength = pinchStrength;
    mHasHand = hasHand;

    if (mMode == kPreviewModeNeverShow) {
        if (isVisible()) {
            hide();
        }
        return;
    }

    if (mMode == kPreviewModeAlwaysShow) {
        if (!isVisible()) {
            repositionRelativeToEmulator();
            show();
        }
    } else if (mMode == kPreviewModeShowWhenDetected) {
        if (hasHand) {
            if (mHideTimer) {
                mHideTimer->stop();
            } else {
                derror("[HandPreview] hide timer is null while showing preview");
            }
            if (!isVisible()) {
                repositionRelativeToEmulator();
                show();
            }
        } else if (isVisible()) {
            if (mHideTimer) {
                mHideTimer->start(kPreviewHideDelayMs);
            } else {
                derror("[HandPreview] hide timer is null while hiding preview");
                hide();
            }
        }
    }

    updateHandLabel();
    update();
}

void HandPreviewWindow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRect bgRect = rect();
    painter.fillRect(bgRect, QColor(20, 20, 20, 255));

    if (mFrame.isNull()) {
        painter.setPen(QColor(255, 255, 255, 120));
        painter.drawText(bgRect.marginsRemoved(QMargins(0, 36, 0, 0)),
                         Qt::AlignCenter,
                         QStringLiteral("Waiting for camera..."));
        return;
    }

    const QRect imageRect = bgRect.marginsRemoved(QMargins(0, 36, 0, 0));
    painter.drawImage(imageRect, mFrame);

    if (!mHasHand || mLandmarks.isEmpty()) {
        return;
    }

    static const int boneConnections[][2] = {
            {(int)XrHandJointEXT::XR_HAND_JOINT_PALM_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_PROXIMAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_TIP_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_WRIST_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_PROXIMAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_INTERMEDIATE_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_DISTAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_INDEX_TIP_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_INDEX_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_INTERMEDIATE_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_DISTAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_TIP_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_MIDDLE_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_RING_PROXIMAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_RING_INTERMEDIATE_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_RING_DISTAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_RING_TIP_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_RING_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_METACARPAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_INTERMEDIATE_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT},
            {(int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_DISTAL_EXT,
             (int)XrHandJointEXT::XR_HAND_JOINT_LITTLE_TIP_EXT},
    };

    auto mapPoint = [imageRect](const QVector3D& pt) -> QPointF {
        return QPointF(imageRect.x() + pt.x() * imageRect.width(),
                       imageRect.y() + pt.y() * imageRect.height());
    };

    const float pointRadius = 4.0f;
    const float lineThickness = 2.0f;
    const QColor boneColor =
            mIsRight ? QColor(86, 77, 255, 180) : QColor(0, 200, 150, 180);
    const QColor pointColor =
            mIsRight ? QColor(120, 110, 255, 255) : QColor(0, 230, 180, 255);
    const QColor pinchColor(255, 80, 80, 255);

    painter.setPen(QPen(boneColor, lineThickness));
    for (const auto& conn : boneConnections) {
        if (conn[0] < mLandmarks.size() && conn[1] < mLandmarks.size()) {
            painter.drawLine(mapPoint(mLandmarks[conn[0]]),
                             mapPoint(mLandmarks[conn[1]]));
        }
    }

    painter.setPen(Qt::NoPen);
    for (int i = 0; i < mLandmarks.size(); ++i) {
        const QPointF pt = mapPoint(mLandmarks[i]);
        painter.setBrush((i == (int)XrHandJointEXT::XR_HAND_JOINT_THUMB_DISTAL_EXT &&
                          mPinchActive)
                                 ? pinchColor
                                 : pointColor);
        painter.drawEllipse(pt, pointRadius, pointRadius);
    }

    if (mPinchActive) {
        painter.setPen(pinchColor);
        painter.setFont(QFont(QStringLiteral("Arial"), 14, QFont::Bold));
        painter.drawText(imageRect.adjusted(10, 10, -10, -10),
                         Qt::AlignLeft | Qt::AlignTop,
                         QStringLiteral("PINCH"));
    }
}

void HandPreviewWindow::closeEvent(QCloseEvent* event) {
    HandRuntimeConfig::setPreviewWindowMode(kPreviewModeNeverShow);
    event->accept();
    hide();
}

void HandPreviewWindow::updateHandLabel() {
    if (!mHandLabel || !mPinchLabel) {
        return;
    }

    if (!mHasHand) {
        mHandLabel->setText(QStringLiteral("No Hand"));
        mHandLabel->setStyleSheet(
                "color: rgba(255, 255, 255, 0.5); font-size: 13px; font-weight: 600;");
    } else {
        mHandLabel->setText(
                mIsRight ? QStringLiteral("Right Hand") : QStringLiteral("Left Hand"));
        const QColor c = mIsRight ? QColor(86, 77, 255) : QColor(0, 200, 150);
        mHandLabel->setStyleSheet(
                QString("color: rgba(%1, %2, %3, 0.9); font-size: 13px; font-weight: 600;")
                        .arg(c.red())
                        .arg(c.green())
                        .arg(c.blue()));
    }

    if (mPinchActive) {
        mPinchLabel->setText(
                QString("Pinch: %1%").arg(static_cast<int>(mPinchStrength * 100.0f)));
        mPinchLabel->setStyleSheet(
                "color: rgba(255, 80, 80, 0.9); font-size: 12px; font-weight: 500;");
    } else {
        mPinchLabel->setText(QStringLiteral("Pinch: Inactive"));
        mPinchLabel->setStyleSheet(
                "color: rgba(255, 255, 255, 0.6); font-size: 12px; font-weight: 500;");
    }
}
