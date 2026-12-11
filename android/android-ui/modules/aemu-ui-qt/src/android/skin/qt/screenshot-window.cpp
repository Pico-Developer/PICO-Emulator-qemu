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

#include "screenshot-window.h"

#include "android/skin/qt/screenshot-manager.h"
#ifdef __APPLE__
#include "android/skin/qt/mac-native-window.h"
#endif

#include <QApplication>
#include <QBoxLayout>
#include <QDesktopServices>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPushButton>
#include <QStandardPaths>

// Default auto-hide interval in milliseconds
static constexpr int kAutoHideIntervalMs = 5000;

// Logical canvas size used to render screenshot preview
static constexpr QSize kPreviewCanvasSize = QSize(222, 222);

// Overall window size (logical pixels)
static constexpr QSize kWindowSize = QSize(230, 274);

static constexpr int kCropMaskAlpha = 145;
static constexpr int kCropBorderAlpha = 90;

// Translation context for UI elements
static constexpr char kWinCtxName[] = "ScreenShotWindow";
static constexpr char kOpenBtnName[] = "Open";
static constexpr char kSaveAsBtnName[] = "Save As";
static constexpr char kShowInFolderBtnName[] = "Show in folder";
static constexpr char kDeleteBtnName[] = "Delete";

ScreenShotWindow::ScreenShotWindow(QWidget* parent) : QFrame(parent) {
    // Frameless, translucent window that shows a floating screenshot preview.
    Qt::WindowFlags windowFlags = Qt::Window;
    windowFlags |= Qt::FramelessWindowHint;
    windowFlags |= Qt::NoDropShadowWindowHint;
    setWindowFlags(windowFlags);
    setAttribute(Qt::WA_TranslucentBackground);

    // Build UI and context menu, then apply default styling
    this->setupUi();
    this->setupContextMenu();
    this->setDefaultStyle();

    // Auto-hide countdown runs off a periodic tick. This avoids relying on
    // enter/leave/mouse-move delivery, which can be unreliable with popups.
    mAutoHideTickTimer.reset(new QTimer(this));
    mAutoHideTickTimer->setSingleShot(false);
    mAutoHideTickTimer->setTimerType(Qt::CoarseTimer);
    mAutoHideTickTimer->setInterval(50);
    connect(mAutoHideTickTimer.get(), &QTimer::timeout, this,
            &ScreenShotWindow::onAutoHideTick);

    // Deletes current image and hides the window
    connect(mDeleteButton, &QPushButton::clicked, this,
            &ScreenShotWindow::onImageDelete);
    // launches image with system default app
    connect(mOpenButton, &QPushButton::clicked, this,
            &ScreenShotWindow::onImageOpen);

    // Default "Save As" directory: user's desktop
    mImageSavePath =
            QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
}

ScreenShotWindow::~ScreenShotWindow() {
    if (mAutoHideTickTimer) {
        mAutoHideTickTimer->stop();
    }
}

void ScreenShotWindow::updateTheme(const QString& styleQss) {
    setStyleSheet(styleQss);
    if (mContextMenu) {
        mContextMenu->setStyleSheet(styleQss);
    }
}

void ScreenShotWindow::setImageFilePath(const QString& filePath,
                                        const QImage& previewImage,
                                        bool force16By9) {
    const QFileInfo fileInfo(filePath);
    if (!fileInfo.exists() || !fileInfo.isFile()) {
        return;
    }

    const QString absFilePath = fileInfo.absoluteFilePath();
    mImageFilePath = QDir::toNativeSeparators(absFilePath);
    if (previewImage.isNull()) {
        updateImage();
    } else {
        updateImage(previewImage, force16By9);
    }

    // Restart the countdown whenever a new screenshot is shown.
    mAutoHideRemainingMs = kAutoHideIntervalMs;
    mAutoHidePaused = false;

    // Reset baseline to avoid a large first tick delta.
    resetAutoHideTickBaseline();
    if (mAutoHideTickTimer && !mAutoHideTickTimer->isActive()) {
        mAutoHideTickTimer->start();
    }
}

bool ScreenShotWindow::isCursorOverInteractiveRegion() const {
    const bool windowVisible = isVisible();
    const bool menuVisible = (mContextMenu && mContextMenu->isVisible());
    if (!windowVisible && !menuVisible) {
        return false;
    }

    // Use global geometry hit-testing instead of QApplication::widgetAt().
    // Popups may grab the mouse or be native, making widgetAt()/enter/leave
    // unreliable across platforms.
    const QPoint cursorPos = QCursor::pos();

    if (menuVisible && mContextMenu->geometry().contains(cursorPos)) {
        return true;
    }

    return windowVisible && frameGeometry().contains(cursorPos);
}

void ScreenShotWindow::setDefaultSavePath(const QString& directoryPath) {
    if (QDir(directoryPath).exists()) {
        mImageSavePath = directoryPath;
    }
}

void ScreenShotWindow::updateTranslateText(const QString&) {
    // Keep using external translator via trs()
    if (mActionOpen) {
        mActionOpen->setText(trs(kOpenBtnName));
    }

    if (mActionSaveAs) {
        mActionSaveAs->setText(trs(kSaveAsBtnName));
    }

    if (mActionShowInFolder) {
        mActionShowInFolder->setText(trs(kShowInFolderBtnName));
    }

    if (mActionDelete) {
        mActionDelete->setText(trs(kDeleteBtnName));
    }
}

void ScreenShotWindow::setupUi() {
    // Main panel with preview and its action buttons
    setFixedSize(kWindowSize);

    mMainWidget = new QWidget(this);
    mMainWidget->setGeometry(rect());
    mMainWidget->setObjectName("MainWidget");

    // Area that shows the captured screenshot
    mImageLabel = new QLabel(this);
    mImageLabel->setObjectName("ImageLabel");
    mImageLabel->setFixedSize(kPreviewCanvasSize);
    mImageLabel->setScaledContents(false);
    mImageLabel->setAlignment(Qt::AlignCenter);

    // Buttons below preview: delete(left),open(right)
    mDeleteButton = new QPushButton(this);
    mDeleteButton->setObjectName("DelBtn");
    mDeleteButton->setFixedSize(32, 32);
    mDeleteButton->setFlat(true);

    mOpenButton = new QPushButton(this);
    mOpenButton->setObjectName("OpenBtn");
    mOpenButton->setFixedSize(32, 32);
    mOpenButton->setFlat(true);

    // Button row layout: [Delete]<=>space<=>[Open]
    mButtonsLayout = new QHBoxLayout;
    mButtonsLayout->setContentsMargins(4, 4, 4, 4);
    mButtonsLayout->addWidget(mDeleteButton);
    mButtonsLayout->addStretch(4);
    mButtonsLayout->addWidget(mOpenButton);

    // Stack everything: preview on top, buttons at bottom
    mMainVBoxLayout = new QVBoxLayout;
    mMainVBoxLayout->setContentsMargins(4, 4, 4, 4);
    mMainVBoxLayout->setSpacing(4);
    mMainVBoxLayout->addWidget(mImageLabel);
    mMainVBoxLayout->addLayout(mButtonsLayout);
    mMainWidget->setLayout(mMainVBoxLayout);
}

void ScreenShotWindow::setupContextMenu() {
    // Use default context menu mechanism so right-click events trigger
    // contextMenuEvent() on this widget
    setContextMenuPolicy(Qt::DefaultContextMenu);

    // Create the popup menu used for screenshot actions
    mContextMenu.reset(new QMenu(this));
    mContextMenu->setObjectName("ScreenShotMenu");
    Qt::WindowFlags winFlags = mContextMenu->windowFlags();
    mContextMenu->setWindowFlags(winFlags | Qt::FramelessWindowHint);
    mContextMenu->setAttribute(Qt::WA_TranslucentBackground);
    // Track menu visibility to coordinate auto-hide behavior
    connect(mContextMenu.get(), &QMenu::aboutToShow, this,
            &ScreenShotWindow::onMenuAboutToShow);
    connect(mContextMenu.get(), &QMenu::aboutToHide, this,
            &ScreenShotWindow::onMenuAboutToHide);

    // Open action: launches current image with system default app
    mActionOpen = new QAction(trs(kOpenBtnName), this);
    connect(mActionOpen, &QAction::triggered, this,
            &ScreenShotWindow::onImageOpen);
    mContextMenu->addAction(mActionOpen);

    // Save As action: prompts user for save location
    mActionSaveAs = new QAction(trs(kSaveAsBtnName), this);
    mActionSaveAs->setShortcut(Qt::CTRL | Qt::Key_S);
    connect(mActionSaveAs, &QAction::triggered, this,
            &ScreenShotWindow::onImageSaveAs);
    mContextMenu->addAction(mActionSaveAs);

    // Show In Folder action: opens folder containing current image
    mActionShowInFolder = new QAction(trs(kShowInFolderBtnName), this);
    connect(mActionShowInFolder, &QAction::triggered, this,
            &ScreenShotWindow::onImageShowInFolder);
    mContextMenu->addAction(mActionShowInFolder);

    // Delete action: removes current image file from disk
    mActionDelete = new QAction(trs(kDeleteBtnName), this);
    connect(mActionDelete, &QAction::triggered, this,
            &ScreenShotWindow::onImageDelete);
    mContextMenu->addAction(mActionDelete);
}

void ScreenShotWindow::setDefaultStyle() {
    QStringList qss;
    qss.append("#MainWidget{background-color:#232426;border-radius:16px;}");
    qss.append("#ImageLabel{background-color:#e9e9e9;border-radius:12px;}");
    qss.append("#ImageLabel{border:1px solid #232426;}");
    qss.append("QPushButton{background-color:#232426;border-radius:8px;}");
    qss.append("QPushButton:hover{background-color:#343537;}");
    qss.append("#DelBtn{qproperty-icon:url(:/pico-dark/screenshot_delete);}");
    qss.append("#OpenBtn{qproperty-icon:url(:/pico-dark/screenshot_open);}");
    qss.append("QPushButton{qproperty-iconSize:24px 24px;}");

    // Context menu styling (background/radius/padding)
    qss.append("QMenu{background-color:#292a2c;}");
    qss.append("QMenu{border-radius:12px;padding:4px;}");
    qss.append("QMenu{border:1px solid rgba(255,255,255,0.08);}");
    qss.append("QMenu::item{background-color:transparent;width:120px;}");
    qss.append("QMenu::item{border-radius:8px;padding:8px 12px;}");
    qss.append("QMenu::item{color:rgba(255,255,255,0.95);}");
    qss.append("QMenu::item:selected{background-color:#564dff;}");
    qss.append("QMenu::item:selected{color:rgb(255,255,255);}");
    qss.append("QMenu::separator{margin:4px 12px;height:1px;}");

    this->setStyleSheet(qss.join(""));
}

QSize ScreenShotWindow::sizeHint() const {
    return kWindowSize;
}

void ScreenShotWindow::showEvent(QShowEvent* event) {
    QFrame::showEvent(event);

#ifdef __APPLE__
    // On macOS, adopt the child NSWindow into the parent's NSWindow so the
    // screenshot window follows the parent in stacking and focus behavior.
    const auto& parentWId = this->parentWidget()->effectiveWinId();
    const auto& childWId = this->effectiveWinId();
    const auto& parentNSWindow = getNSWindow((void*)parentWId);
    const auto& childNSWindow = getNSWindow((void*)childWId);
    if (parentNSWindow && childNSWindow) {
        nsWindowAdopt(parentNSWindow, childNSWindow);
    }
#endif
}

void ScreenShotWindow::contextMenuEvent(QContextMenuEvent*) {
    if (mContextMenu) {
        QPoint offset(10, 0);
        mContextMenu->popup(QCursor::pos() + offset);
    }
}

void ScreenShotWindow::pauseAutoHideCountdown() {
    // Used for modal operations (e.g. Save As dialog) where we should not
    // auto-hide the preview.
    mAutoHidePaused = true;
    resetAutoHideTickBaseline();
}

void ScreenShotWindow::resumeAutoHideCountdown() {
    mAutoHidePaused = false;
    resetAutoHideTickBaseline();
}

void ScreenShotWindow::resetAutoHideTickBaseline() {
    // Baseline for computing the next tick delta.
    if (!mAutoHideClock.isValid()) {
        mAutoHideClock.start();
    }
    mLastAutoHideTickMs = mAutoHideClock.elapsed();
}

void ScreenShotWindow::onAutoHideTick() {
    // Tick-based auto-hide countdown:
    // - Pause while cursor is over the interactive region.
    // - Decrement remaining time otherwise.
    if (!isVisible()) {
        return;
    }

    if (!mAutoHideClock.isValid()) {
        mAutoHideClock.start();
        mLastAutoHideTickMs = mAutoHideClock.elapsed();
        return;
    }

    const qint64 nowMs = mAutoHideClock.elapsed();
    qint64 deltaMs = nowMs - mLastAutoHideTickMs;
    if (deltaMs < 0) {
        deltaMs = 0;
    }
    mLastAutoHideTickMs = nowMs;

    if (mAutoHidePaused || isCursorOverInteractiveRegion()) {
        return;
    }

    // Clamp to avoid large decrements after long stalls (e.g. debugging).
    mAutoHideRemainingMs -= static_cast<int>(qMin<qint64>(deltaMs, 1000));
    if (mAutoHideRemainingMs <= 0) {
        onHideWindow();
    }
}

void ScreenShotWindow::updateImage() {
    QImageReader reader(mImageFilePath);
    reader.setAutoTransform(true);

    const QImage image = reader.read();
    updateImage(image, false);
}

void ScreenShotWindow::updateImage(const QImage& image, bool showCrop) {
    if (image.isNull()) {
        return;
    }

    qreal dpr = mImageLabel->devicePixelRatioF();
    QImage rounded = createRoundedPixmap(image, kPreviewCanvasSize, 12, dpr, showCrop);
    QPixmap pixmap = QPixmap::fromImage(rounded);
    pixmap.setDevicePixelRatio(dpr);
    mImageLabel->setPixmap(pixmap);
    update();
}

QImage ScreenShotWindow::createRoundedPixmap(const QImage& srcImage,
                                             const QSize& outputSize,
                                             int cornerRadius,
                                             qreal dpr,
                                             bool showCrop) {
    if (srcImage.isNull() || !outputSize.isValid()) {
        return QImage();  // return null image if input is invalid
    }

    // outputSize is in logical pixels. Render into device-pixel buffer so
    // thumbnail stays sharp on HiDPI displays.
    const QSize deviceSize(qMax(1, qRound(outputSize.width() * dpr)),
                           qMax(1, qRound(outputSize.height() * dpr)));

    // keep aspect ratio and ensure full image is visible (no cropping)
    const QImage scaledImage = srcImage.scaled(deviceSize, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation);

    QImage outImage(deviceSize, QImage::Format_ARGB32_Premultiplied);
    outImage.fill(Qt::transparent);

    QPainter painter(&outImage);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRect targetRect(QPoint(0, 0), deviceSize);
    QPainterPath clipPath;
    clipPath.addRoundedRect(targetRect, cornerRadius * dpr, cornerRadius * dpr);
    painter.setClipPath(clipPath);

    // Center scaled image inside output rect (letterbox/pillarbox).
    const int dx = (deviceSize.width() - scaledImage.width()) / 2;
    const int dy = (deviceSize.height() - scaledImage.height()) / 2;
    painter.drawImage(QPoint(qMax(0, dx), qMax(0, dy)), scaledImage);

    if (showCrop) {
        const QRect sourceCrop =
                ScreenshotManager::centeredCropRect(srcImage.size());
        if (sourceCrop.isValid() && sourceCrop != srcImage.rect()) {
            const qreal scaleX = static_cast<qreal>(scaledImage.width()) /
                                 srcImage.width();
            const qreal scaleY = static_cast<qreal>(scaledImage.height()) /
                                 srcImage.height();
            const QRectF imageRect(qMax(0, dx), qMax(0, dy),
                                   scaledImage.width(), scaledImage.height());
            const QRectF previewCrop(
                    imageRect.x() + sourceCrop.x() * scaleX,
                    imageRect.y() + sourceCrop.y() * scaleY,
                    sourceCrop.width() * scaleX,
                    sourceCrop.height() * scaleY);

            QPainterPath mask;
            mask.setFillRule(Qt::OddEvenFill);
            mask.addRect(imageRect);
            mask.addRect(previewCrop);
            painter.fillPath(mask, QColor(0, 0, 0, kCropMaskAlpha));

            QPen border(QColor(255, 255, 255, kCropBorderAlpha));
            border.setWidthF(dpr);
            painter.setPen(border);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(previewCrop.adjusted(0.5 * dpr, 0.5 * dpr,
                                                  -0.5 * dpr, -0.5 * dpr));
        }
    }

    // Preserve DPR on QImage as well (useful if callers keep it as QImage).
    outImage.setDevicePixelRatio(dpr);
    return outImage;
}

QString ScreenShotWindow::trs(const QString& key) {
    return qApp->translate(kWinCtxName, qPrintable(key));
}

void ScreenShotWindow::onImageOpen() {
    const QFileInfo fileInfo(mImageFilePath);
    if (!fileInfo.exists()) {
        return;
    }

    // Open current screenshot with system default application
    const QUrl url = QUrl::fromLocalFile(fileInfo.absoluteFilePath());
    QDesktopServices::openUrl(url);
}

void ScreenShotWindow::onImageSaveAs() {
    pauseAutoHideCountdown();

    QScopedPointer<QFileDialog> fileDialog(new QFileDialog);
    fileDialog->setOptions(QFileDialog::DontConfirmOverwrite);
    fileDialog->setWindowTitle(tr("Save As"));
    fileDialog->setAcceptMode(QFileDialog::AcceptSave);
    fileDialog->setFileMode(QFileDialog::AnyFile);
    fileDialog->setDirectory(mImageSavePath);
    fileDialog->setDefaultSuffix("png");
    fileDialog->setNameFilter(tr("Image Files (*.png)"));
    fileDialog->selectFile(mImageFilePath);
    if (fileDialog->exec() == QDialog::Accepted) {
        const QStringList selectedFiles = fileDialog->selectedFiles();
        if (!selectedFiles.isEmpty()) {
            mImageSavePath = fileDialog->directory().path();
            const QString fileName = selectedFiles.first();
            QImage image(mImageFilePath);
            image.save(fileName);
        }
    }
    resumeAutoHideCountdown();
}

void ScreenShotWindow::onImageShowInFolder() {
    QFileInfo fileInfo(mImageFilePath);
    if (fileInfo.exists()) {
        // Reveal screenshot file in system file manager
        const QString absPath = fileInfo.absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(absPath));
    }
}

void ScreenShotWindow::onImageDelete() {
    // Permanently delete current screenshot from disk
    if (!mImageFilePath.isEmpty()) {
        QFile::remove(mImageFilePath);
    }
    onHideWindow();
}

void ScreenShotWindow::onHideWindow() {
    // Fully reset auto-hide state and hide both the preview and its context
    // menu (if present).
    if (mAutoHideTickTimer) {
        mAutoHideTickTimer->stop();
    }
    mAutoHideClock.invalidate();
    mLastAutoHideTickMs = 0;
    mAutoHideRemainingMs = 0;
    mAutoHidePaused = false;

    hide();
    if (mContextMenu) {
        mContextMenu->hide();
    }
}

void ScreenShotWindow::onMenuAboutToShow() {
    // Menu show/hide can happen without mouse movement; resetting the baseline
    // avoids a large delta on the next tick.
    resetAutoHideTickBaseline();
    if (mAutoHideTickTimer && !mAutoHideTickTimer->isActive()) {
        mAutoHideTickTimer->start();
    }
}

void ScreenShotWindow::onMenuAboutToHide() {
    // Menu can hide without mouse movement; re-check after actually hidden.
    QTimer::singleShot(0, this, [this]() {
        resetAutoHideTickBaseline();
        if (mAutoHideTickTimer && !mAutoHideTickTimer->isActive() &&
            isVisible()) {
            mAutoHideTickTimer->start();
        }
    });
}
