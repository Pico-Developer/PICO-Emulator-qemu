// Copyright 2026 ByteDance Ltd. All rights reserved.
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "SpinnerOverlay.h"

#include <QFrame>
#include <QHash>
#include <QHideEvent>
#include <QLabel>
#include <QMovie>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>

#if defined(__APPLE__)
#include "android/skin/qt/mac-native-window.h"
#endif

// ---------------------------------------------------------------------------
// SpinnerWidget
// ---------------------------------------------------------------------------
class SpinnerWidget : public QWidget {
public:
  explicit SpinnerWidget(QWidget *parent = nullptr)
      : QWidget(parent),
        mMovie(new QMovie(QStringLiteral(":/pico-dark/spinner_overlay"),
                          QByteArray(), this)),
        mAnimationLabel(new QLabel(this)) {
    setObjectName("Spinner");
    setFixedSize(48, 48);

    mAnimationLabel->setFixedSize(size());
    mAnimationLabel->setAlignment(Qt::AlignCenter);
    mMovie->setCacheMode(QMovie::CacheNone);
    connect(mMovie, &QMovie::frameChanged, this,
            [this](int frameNumber) { updateFrame(frameNumber); });
  }

protected:
  void showEvent(QShowEvent *event) override {
    QWidget::showEvent(event);
    if (mMovie->isValid() && mMovie->state() != QMovie::Running) {
      mMovie->start();
    }
  }

  void hideEvent(QHideEvent *event) override {
    mMovie->stop();
    QWidget::hideEvent(event);
  }

private:
  void updateFrame(int frameNumber) {
    const qreal devicePixelRatio = devicePixelRatioF();
    if (!qFuzzyCompare(mCachedDevicePixelRatio, devicePixelRatio)) {
      mScaledFrames.clear();
      mCachedDevicePixelRatio = devicePixelRatio;
    }

    auto frame = mScaledFrames.constFind(frameNumber);
    if (frame == mScaledFrames.constEnd()) {
      const QSize targetSize(qRound(width() * devicePixelRatio),
                             qRound(height() * devicePixelRatio));
      QPixmap scaledFrame =
          mMovie->currentPixmap().scaled(targetSize, Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation);
      scaledFrame.setDevicePixelRatio(devicePixelRatio);
      frame = mScaledFrames.insert(frameNumber, std::move(scaledFrame));
    }
    mAnimationLabel->setPixmap(*frame);
  }

  QMovie *mMovie;
  QLabel *mAnimationLabel;
  QHash<int, QPixmap> mScaledFrames;
  qreal mCachedDevicePixelRatio = 0.0;
};

// ---------------------------------------------------------------------------
// SpinnerOverlay
// ---------------------------------------------------------------------------
namespace Ui {

namespace {
constexpr int kOverlayWidth = 256;
constexpr int kOverlayHeight = 174;
constexpr int kVerticalSpacing = 16;
constexpr int kButtonHeight = 32;
constexpr int kAnimationDurationMs = 250;
constexpr qreal kVisibleOpacity = 0.95;

QString overlayStyleSheet(bool backgroundTransparent) {
  return QStringLiteral(R"(
    #SpinnerOverlay {
        background-color: %1;
        border-radius: 16px;
    }
    #SpinnerOverlay QLabel {
        font-size: 13px;
        font-weight: 500;
        color: rgba(255, 255, 255, 0.95);
        background-color: transparent;
    }
    #SpinnerOverlay QPushButton {
        border-radius: 8px;
        font-size: 12px;
        font-weight: 500;
        color: rgba(255, 255, 255, 0.70);
        background-color: #434343;
    }
    #SpinnerOverlay QPushButton:hover {
        background-color: #454647;
    }
    #SpinnerOverlay QPushButton:pressed {
        background-color: #535455;
    }
)")
      .arg(backgroundTransparent ? QStringLiteral("transparent")
                                 : QStringLiteral("#333333"));
}
} // namespace

// -- construction -----------------------------------------------------------

SpinnerOverlay::SpinnerOverlay(QWidget *parent)
    : SpinnerOverlay(QString(), parent) {}

SpinnerOverlay::SpinnerOverlay(const QString &text, QWidget *parent)
    : QWidget(parent) {
  // On macOS, Qt::Dialog is needed so the overlay appears above the parent;
  // on other platforms, Qt::Tool provides the same behavior without a taskbar
  // entry.
#ifdef __APPLE__
  Qt::WindowFlags flag = Qt::Dialog;
#else
  Qt::WindowFlags flag = Qt::Tool;
#endif
  setWindowFlags(flag | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
  setAttribute(Qt::WA_ShowWithoutActivating);
  setAttribute(Qt::WA_OpaquePaintEvent, true);
  setAttribute(Qt::WA_NoSystemBackground, true);
  setAttribute(Qt::WA_TranslucentBackground, true);
  setFocusPolicy(Qt::NoFocus);
  setFixedSize(kOverlayWidth, kOverlayHeight);

  auto *frame = new QFrame(this);
  frame->setObjectName("SpinnerOverlay");

  auto *topLayout = new QVBoxLayout(this);
  topLayout->setContentsMargins(0, 0, 0, 0);
  topLayout->addWidget(frame);

  auto *innerLayout = new QVBoxLayout(frame);
  innerLayout->setContentsMargins(24, 24, 24, 24);
  innerLayout->setSpacing(kVerticalSpacing);
  innerLayout->addStretch();

  auto *spinner = new SpinnerWidget(frame);
  innerLayout->addWidget(spinner, 0, Qt::AlignHCenter);

  mLabel = new QLabel(text, frame);
  mLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
  mLabel->setWordWrap(true);
  mLabel->setVisible(!text.isEmpty());
  innerLayout->addWidget(mLabel);

  mActionButton = new QPushButton(frame);
  mActionButton->setFixedHeight(kButtonHeight);
  mActionButton->hide();
  connect(mActionButton, &QPushButton::clicked, this,
          &SpinnerOverlay::onActionButtonClicked);
  innerLayout->addWidget(mActionButton);

  innerLayout->addStretch();
  setStyleSheet(overlayStyleSheet(false));
}

// -- public -----------------------------------------------------------------

void SpinnerOverlay::setText(const QString &text) {
  mLabel->setText(text);
  mLabel->setVisible(!text.isEmpty());
}

void SpinnerOverlay::setActionButton(const QString& text,
                                     OverlayButtonFunc callback) {
    mActionCallback = std::move(callback);
    mActionButton->setText(text);
    mActionButton->setVisible(!text.isEmpty());
}

void SpinnerOverlay::setBackgroundTransparent(bool transparent) {
  setStyleSheet(overlayStyleSheet(transparent));
}

void SpinnerOverlay::setTextWordWrap(bool wordWrap) {
  mLabel->setWordWrap(wordWrap);
}

void SpinnerOverlay::showAnimated(CompletionCallback onShown) {
  if (!isVisible()) {
    setWindowOpacity(0.0);
    QWidget::show();
  }
  startFadeAnimation(kVisibleOpacity, [this, onShown = std::move(onShown)] {
    if (onShown) {
      onShown(this);
    }
  });
}

void SpinnerOverlay::hideAnimated(CompletionCallback onHidden) {
  if (!isVisible()) {
    if (onHidden) {
      onHidden(this);
    }
    return;
  }
  startFadeAnimation(0.0, [this, onHidden = std::move(onHidden)] {
    QWidget::hide();
    if (onHidden) {
      onHidden(this);
    }
  });
}

// -- protected --------------------------------------------------------------

void SpinnerOverlay::showEvent(QShowEvent *event) {
  // On macOS, adopt this window as a child of the parent's NSWindow so the
  // window manager moves/hides them together automatically.
#ifdef __APPLE__
  WId parentWid = parentWidget()->effectiveWinId();
  parentWid = (WId)getNSWindow((void *)parentWid);

  WId wid = effectiveWinId();
  Q_ASSERT(wid && parentWid);
  wid = (WId)getNSWindow((void *)wid);
  nsWindowAdopt((void *)parentWid, (void *)wid);
#endif
  QWidget::showEvent(event);
}

// -- private slots ----------------------------------------------------------

void SpinnerOverlay::onActionButtonClicked() {
  if (mActionCallback) {
    mActionCallback();
  }
}

// -- private ----------------------------------------------------------------

void SpinnerOverlay::startFadeAnimation(qreal target,
                                        std::function<void()> onFinished) {
  // Interrupting a running animation: stop() does NOT emit finished(),
  // so the previous callback is safely discarded. QPointer auto-nulls
  // after DeleteWhenStopped deletes the old animation object.
  if (mFadeAnimation) {
    mFadeAnimation->stop();
  }

  // Scale duration proportionally to remaining distance so that
  // interrupted animations don't replay the full duration.
  const qreal current = windowOpacity();
  const int duration =
      qMax(1, static_cast<int>(kAnimationDurationMs * qAbs(target - current) /
                               kVisibleOpacity));

  mFadeAnimation = new QPropertyAnimation(this, "windowOpacity");
  mFadeAnimation->setStartValue(current);
  mFadeAnimation->setEndValue(target);
  mFadeAnimation->setDuration(duration);

  if (onFinished) {
    connect(mFadeAnimation, &QPropertyAnimation::finished, this,
            std::move(onFinished));
  }

  mFadeAnimation->start(QAbstractAnimation::DeleteWhenStopped);
}

} // namespace Ui
