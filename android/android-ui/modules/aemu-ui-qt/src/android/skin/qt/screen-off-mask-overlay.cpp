// Copyright 2026 ByteDance Ltd.
//
// SPDX-License-Identifier: Apache-2.0

#include "android/skin/qt/screen-off-mask-overlay.h"

#include <algorithm>

#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QShowEvent>
#include <QVBoxLayout>

#ifdef __APPLE__
#include "android/skin/qt/mac-native-window.h"
#endif

namespace {
constexpr char kObjectName[] = "ScreenOffMaskOverlay";
constexpr char kIconName[] = "ScreenOffMaskIcon";
constexpr char kTitleName[] = "ScreenOffMaskTitle";
constexpr char kSubtitleName[] = "ScreenOffMaskSubtitle";
// AppKit does not expose the native window corner radius as a public constant.
// Keep this aligned with the current macOS window appearance used by the app.
constexpr float kMacBottomCornerRadiusPx = 16.0f;
#ifdef Q_OS_WIN
constexpr qreal kWinBottomCornerRadiusPx = 9.0;

QPainterPath createBottomRoundedPath(const QRectF& rect, qreal radius) {
    if (rect.isEmpty() || radius <= 0.0) {
        QPainterPath path;
        path.addRect(rect);
        return path;
    }

    const qreal clampedRadius =
            std::min(radius, std::min(rect.width(), rect.height()) / 2.0);
    const qreal left = rect.left();
    const qreal top = rect.top();
    const qreal right = rect.right();
    const qreal bottom = rect.bottom();

    QPainterPath path;
    path.moveTo(left, top);
    path.lineTo(right, top);
    path.lineTo(right, bottom - clampedRadius);
    path.quadTo(right, bottom, right - clampedRadius, bottom);
    path.lineTo(left + clampedRadius, bottom);
    path.quadTo(left, bottom, left, bottom - clampedRadius);
    path.closeSubpath();
    return path;
}
#endif

const QString& kStyleSheet() {
    static const QString s = QStringLiteral(R"(
    #ScreenOffMaskOverlay {
      background-color: transparent;
    }
    #ScreenOffMaskIcon {
      background-color: transparent;
    }
    #ScreenOffMaskTitle {
      font-size: 20px;
      font-weight: 500;
      color: rgba(255, 255, 255, 0.75);
      background-color: transparent;
    }
    #ScreenOffMaskSubtitle {
      font-size: 12px;
      font-weight: 500;
      color: rgba(255, 255, 255, 0.45);
      background-color: transparent;
    }
  )");
    return s;
}

}  // namespace

ScreenOffMaskOverlay::ScreenOffMaskOverlay(QWidget* parent) : QWidget(parent) {
#ifdef __APPLE__
    Qt::WindowFlags baseFlag = Qt::Dialog;
#else
    Qt::WindowFlags baseFlag = Qt::Tool;
#endif
    setWindowFlags(baseFlag | Qt::FramelessWindowHint |
                   Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);

    setObjectName(QLatin1String(kObjectName));
    mIconResource = QStringLiteral(":/pico-dark/tool_power");

    mLayout = new QVBoxLayout(this);
    mLayout->setContentsMargins(0, 0, 0, 0);
    mLayout->setSpacing(mContentSpacingPx);
    mLayout->addStretch();

    mIconLabel = new QLabel(this);
    mIconLabel->setObjectName(QLatin1String(kIconName));
    mIconLabel->setFixedSize(mIconSizePx, mIconSizePx);
    mIconLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    mIconLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    mLayout->addWidget(mIconLabel, 0, Qt::AlignHCenter);

    mTitleLabel = new QLabel(this);
    mTitleLabel->setObjectName(QLatin1String(kTitleName));
    mTitleLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    mLayout->addWidget(mTitleLabel, 0, Qt::AlignHCenter);

    mSubtitleLabel = new QLabel(this);
    mSubtitleLabel->setObjectName(QLatin1String(kSubtitleName));
    mSubtitleLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    mLayout->addWidget(mSubtitleLabel, 0, Qt::AlignHCenter);

    mLayout->addStretch();

    setStyleSheet(kStyleSheet());
    updateIconPixmap();
}

QString ScreenOffMaskOverlay::iconResource() const {
    return mIconResource;
}

void ScreenOffMaskOverlay::setIconResource(const QString& resource) {
    if (mIconResource == resource) {
        return;
    }
    mIconResource = resource;
    updateIconPixmap();
}

int ScreenOffMaskOverlay::overlayAlpha() const {
    return mOverlayAlpha;
}

void ScreenOffMaskOverlay::setOverlayAlpha(int alpha) {
    const int clamped = std::clamp(alpha, 0, 255);
    if (mOverlayAlpha == clamped) {
        return;
    }
    mOverlayAlpha = clamped;
    update();
}

int ScreenOffMaskOverlay::iconSize() const {
    return mIconSizePx;
}

void ScreenOffMaskOverlay::setIconSize(int sizePx) {
    const int clamped = std::max(1, sizePx);
    if (mIconSizePx == clamped) {
        return;
    }
    mIconSizePx = clamped;
    if (mIconLabel) {
        mIconLabel->setFixedSize(mIconSizePx, mIconSizePx);
    }
    updateIconPixmap();
}

int ScreenOffMaskOverlay::contentSpacing() const {
    return mContentSpacingPx;
}

void ScreenOffMaskOverlay::setContentSpacing(int spacingPx) {
    const int clamped = std::max(0, spacingPx);
    if (mContentSpacingPx == clamped) {
        return;
    }
    mContentSpacingPx = clamped;
    if (mLayout) {
        mLayout->setSpacing(mContentSpacingPx);
    }
}

void ScreenOffMaskOverlay::setTitleText(const QString& text) {
    if (mTitleLabel->text() == text) {
        return;
    }
    mTitleLabel->setText(text);
}

void ScreenOffMaskOverlay::setSubtitleText(const QString& text) {
    if (mSubtitleLabel->text() == text) {
        return;
    }
    mSubtitleLabel->setText(text);
}

void ScreenOffMaskOverlay::setBottomReservedHeight(int px) {
    const int bottomReservedHeightPx = std::max(0, px);
    if (mBottomReservedHeightPx == bottomReservedHeightPx) {
        return;
    }
    mBottomReservedHeightPx = bottomReservedHeightPx;
    mLayout->setContentsMargins(0, 0, 0, mBottomReservedHeightPx);
}

void ScreenOffMaskOverlay::showAtGlobalRect(const QRect& globalRect) {
    if (geometry() != globalRect) {
        setGeometry(globalRect);
    }
    if (!isVisible()) {
        show();
    }
}

void ScreenOffMaskOverlay::hideOverlay() {
    if (isVisible()) {
        hide();
    }
}

void ScreenOffMaskOverlay::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateNativeCorners();
}

void ScreenOffMaskOverlay::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateNativeCorners();

#ifdef __APPLE__
    QWidget* parent = parentWidget();
    if (!parent) {
        return;
    }

    WId parentWid = parent->effectiveWinId();
    WId childWid = effectiveWinId();
    void* parentNSWindow = getNSWindow((void*)parentWid);
    void* childNSWindow = getNSWindow((void*)childWid);
    if (parentNSWindow && childNSWindow && parentNSWindow != childNSWindow) {
        nsWindowAdopt(parentNSWindow, childNSWindow);
    }
#endif
}

void ScreenOffMaskOverlay::updateNativeCorners() {
#ifdef __APPLE__
    void* nsWindow = getNSWindow((void*)effectiveWinId());
    nsWindowSetContentRoundedCorners(nsWindow, kMacBottomCornerRadiusPx, false,
                                     false, true, true);
#endif
}

void ScreenOffMaskOverlay::updateIconPixmap() {
    if (!mIconLabel) {
        return;
    }
    if (mIconResource.isEmpty()) {
        mIconLabel->clear();
        return;
    }
    mIconLabel->setPixmap(
            QIcon(mIconResource).pixmap(mIconSizePx, mIconSizePx));
}

void ScreenOffMaskOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QColor overlayColor(0, 0, 0, mOverlayAlpha);

#ifdef Q_OS_WIN
    QWidget* parent = parentWidget();
    const bool parentMaximized =
            parent && (parent->windowState().testFlag(Qt::WindowMaximized) ||
                       parent->windowState().testFlag(Qt::WindowFullScreen));
    if (!parentMaximized) {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(overlayColor);
        // Inset the painted path slightly so the antialiased left/right/bottom
        // edges line up with the content area instead of visually bleeding
        // 1px past the mask geometry.
        const QRectF drawRect = QRectF(rect()).adjusted(1.0, 0.0, -1.0, -1.0);
        p.drawPath(createBottomRoundedPath(drawRect, kWinBottomCornerRadiusPx));
        return;
    }
#endif

    p.fillRect(rect(), overlayColor);
}

void ScreenOffMaskOverlay::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        emit clicked();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}
