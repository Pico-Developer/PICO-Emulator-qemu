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

#pragma once

#include <QPointer>
#include <QWidget>
#include <functional>

class QLabel;
class QPropertyAnimation;
class QPushButton;
class QShowEvent;

namespace Ui {

// A frameless, translucent top-level overlay that displays a spinning indicator
// with an optional text label and action button. The parent window is
// responsible for positioning this overlay (e.g. in moveEvent/resizeEvent)
// since it is a top-level widget (Qt::Tool).
class SpinnerOverlay : public QWidget {
  Q_OBJECT

public:
  using CompletionCallback = std::function<void(SpinnerOverlay *self)>;
  using OverlayButtonFunc = std::function<void()>;

  explicit SpinnerOverlay(QWidget *parent = nullptr);
  explicit SpinnerOverlay(const QString &text, QWidget *parent = nullptr);

  // Both setText and setActionButton auto-hide the element when text is empty.
  void setText(const QString &text);
  void setActionButton(const QString& text, OverlayButtonFunc callback);
  void setBackgroundTransparent(bool transparent);
  void setTextWordWrap(bool wordWrap);

  void showAnimated(CompletionCallback onShown = nullptr);
  void hideAnimated(CompletionCallback onHidden = nullptr);

protected:
  void showEvent(QShowEvent *event) override;

private slots:
  void onActionButtonClicked();

private:
  void startFadeAnimation(qreal target,
                          std::function<void()> onFinished = nullptr);

  QLabel *mLabel = nullptr;
  QPushButton *mActionButton = nullptr;
  OverlayButtonFunc mActionCallback;
  QPointer<QPropertyAnimation> mFadeAnimation;
};

} // namespace Ui
