/*
 * Copyright (c) 2026 ByteDance Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#pragma once
#include <QElapsedTimer>
#include <QFrame>
#include <QMenu>
#include <QScopedPointer>
#include <QTimer>

class QHBoxLayout;
class QImage;
class QLabel;
class QPushButton;
class QVBoxLayout;

// Small window that shows a screenshot preview with quick actions.
//
// The window is frameless and translucent, displaying the latest screenshot
// together with "open", "save as", "show in folder" and "delete" actions.
// It auto-hides after a short delay when the user is not interacting with it
// (no hover over the preview and no context menu visible).
class ScreenShotWindow : public QFrame {
    Q_OBJECT

public:
    ScreenShotWindow(QWidget* parent = nullptr);
    ~ScreenShotWindow();

    void updateTheme(const QString& styleQss);

    // Updates the preview image and restarts the auto-hide countdown.
    void setImageFilePath(const QString& filePath,
                          const QImage& previewImage,
                          bool force16By9);

    // Sets the default directory for "Save As".
    void setDefaultSavePath(const QString& directoryPath);

    void updateTranslateText(const QString& lang);

protected:
    QSize sizeHint() const override;
    void showEvent(QShowEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void setupUi();
    void setupContextMenu();
    void setDefaultStyle();

    // Auto-hide policy: pause the countdown while the cursor is over the
    // interactive region (the floating preview window or its context menu).
    void pauseAutoHideCountdown();
    void resumeAutoHideCountdown();

    // Records the current tick baseline so the next tick can compute a delta.
    void resetAutoHideTickBaseline();

    // Advances countdown based on elapsed time (only when not paused and not
    // hovered).
    void onAutoHideTick();

    // Returns true when cursor is over the floating preview window or its menu.
    bool isCursorOverInteractiveRegion() const;
    void updateImage();
    void updateImage(const QImage& image, bool showCrop);
    QImage createRoundedPixmap(const QImage& srcPixmap,
                               const QSize& outputSize,
                               int cornerRadius,
                               qreal dpr,
                               bool showCrop = false);
    QString trs(const QString& key);

private slots:
    void onImageOpen();
    void onImageSaveAs();
    void onImageShowInFolder();
    void onImageDelete();
    void onHideWindow();
    void onMenuAboutToShow();
    void onMenuAboutToHide();

private:
    // UI elements
    QWidget* mMainWidget = nullptr;
    QVBoxLayout* mMainVBoxLayout = nullptr;
    QHBoxLayout* mButtonsLayout = nullptr;
    QLabel* mImageLabel = nullptr;
    QPushButton* mDeleteButton = nullptr;
    QPushButton* mOpenButton = nullptr;

    // Absolute path of image being previewed
    QString mImageFilePath;
    // Default directory used when opening "Save As" dialog
    QString mImageSavePath;

    // Context menu and actions
    QScopedPointer<QMenu> mContextMenu;
    QAction* mActionOpen = nullptr;
    QAction* mActionSaveAs = nullptr;
    QAction* mActionShowInFolder = nullptr;
    QAction* mActionDelete = nullptr;

    // Periodic tick that advances the countdown (Qt-only; does not rely on
    // enter/leave/mouse-move delivery).
    QScopedPointer<QTimer> mAutoHideTickTimer;

    // Monotonic clock used to compute precise tick-to-tick deltas.
    QElapsedTimer mAutoHideClock;
    qint64 mLastAutoHideTickMs = 0;

    // Explicit pause flag used for modal UI flows (e.g. "Save As" dialog).
    bool mAutoHidePaused = false;

    // Remaining milliseconds until auto-hide triggers.
    int mAutoHideRemainingMs = 0;
};
