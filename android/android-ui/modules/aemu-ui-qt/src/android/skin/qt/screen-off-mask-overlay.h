// Copyright 2026 ByteDance Ltd.
//
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <QRect>
#include <QString>
#include <QWidget>

class QLabel;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;
class QShowEvent;
class QVBoxLayout;

// A full-window translucent overlay used to indicate that the guest display is
// suspended. The overlay paints its own background to ensure consistent opacity
// across window systems.
//
// QSS hooks:
// - ScreenOffMaskOverlay (root widget objectName)
// - ScreenOffMaskIcon / ScreenOffMaskTitle / ScreenOffMaskSubtitle
class ScreenOffMaskOverlay final : public QWidget {
    Q_OBJECT
    Q_PROPERTY(QString iconResource READ iconResource WRITE setIconResource)
    Q_PROPERTY(int overlayAlpha READ overlayAlpha WRITE setOverlayAlpha)
    Q_PROPERTY(int iconSize READ iconSize WRITE setIconSize)
    Q_PROPERTY(int contentSpacing READ contentSpacing WRITE setContentSpacing)

public:
    explicit ScreenOffMaskOverlay(QWidget* parent = nullptr);

    QString iconResource() const;
    void setIconResource(const QString& resource);

    int overlayAlpha() const;
    void setOverlayAlpha(int alpha);

    int iconSize() const;
    void setIconSize(int sizePx);

    int contentSpacing() const;
    void setContentSpacing(int spacingPx);

    void setTitleText(const QString& text);
    void setSubtitleText(const QString& text);
    // Reserves bottom space (in pixels) so that the content stays visually
    // centered when a bottom toolbar is present.
    void setBottomReservedHeight(int px);

    void showAtGlobalRect(const QRect& globalRect);
    void hideOverlay();

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void updateNativeCorners();
    void updateIconPixmap();

    QVBoxLayout* mLayout = nullptr;
    QLabel* mIconLabel = nullptr;
    QLabel* mTitleLabel = nullptr;
    QLabel* mSubtitleLabel = nullptr;
    int mBottomReservedHeightPx = 0;
    QString mIconResource;
    int mOverlayAlpha = 255;
    int mIconSizePx = 60;
    int mContentSpacingPx = 8;
};
