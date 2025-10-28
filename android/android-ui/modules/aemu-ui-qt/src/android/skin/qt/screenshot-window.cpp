#include "screenshot-window.h"
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QPainter>
#include <QPainterPath>
#include "android/skin/qt/dpi-aware-window.h"
#include "ui_screenshot-window.h"

ScreenShotWindow::ScreenShotWindow(QWidget* parent)
    : QFrame(parent), mUi(new Ui::ScreenShotWindow) {
    mUi->setupUi(this);
    Qt::WindowFlags flag = Qt::Window;
    setWindowFlags(flag | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);

    auto factor = DpiAwareWindow::scaleFactor(this);
    mBorderWidth = 4 * qMin(factor.x(), factor.y());
    mBorderRadius = 16 * qMin(factor.x(), factor.y());
    mBorderColor = QColor(0, 0, 0, 128);

    addContextMenuActions();
    setContextMenuPolicy(Qt::DefaultContextMenu);

    mUi->labelShowImage->setMouseTracking(true);
    mUi->labelShowImage->installEventFilter(this);

    mDefaultSavePath = QDir::homePath();
    mWatchdogTimer.reset(new QTimer(this));
    mWatchdogTimer->setInterval(5000);
    connect(mWatchdogTimer.get(), &QTimer::timeout, this,
            &ScreenShotWindow::onHideWindow);
}

ScreenShotWindow::~ScreenShotWindow() {
    delete mUi;
}

QColor ScreenShotWindow::borderColor() const {
    return mBorderColor;
}

void ScreenShotWindow::setBorderColor(const QColor& color) {
    if (mBorderColor == color) {
        return;
    }

    mBorderColor = color;
}

int ScreenShotWindow::borderWidth() const {
    return mBorderWidth;
}

void ScreenShotWindow::setBorderWidth(int width) {
    if (mBorderWidth == width) {
        return;
    }

    auto factor = DpiAwareWindow::scaleFactor(this);
    mBorderWidth = width * qMin(factor.x(), factor.y());
}

int ScreenShotWindow::borderRadius() const {
    return mBorderRadius;
}

void ScreenShotWindow::setBorderRadius(int radius) {
    if (mBorderRadius == radius) {
        return;
    }

    auto factor = DpiAwareWindow::scaleFactor(this);
    mBorderRadius = radius * qMin(factor.x(), factor.y());
}

void ScreenShotWindow::setImageFilePath(const QString& filename) {
    QFileInfo fileInfo(filename);
    if (fileInfo.exists()) {
        QString absFilePath = fileInfo.absoluteFilePath();
        this->mImageFilePath = QDir::toNativeSeparators(absFilePath);
        this->mScreenshotImage = QPixmap(this->mImageFilePath);

        refreshImage();
        mWatchdogTimer->start();
    }
}

void ScreenShotWindow::setDefaultSavePath(const QString& path) {
    if (QDir(path).exists()) {
        this->mDefaultSavePath = path;
    }
}

void ScreenShotWindow::updateTheme(const QString& styleQss) {
    this->setStyleSheet(styleQss);
    mContextMenu->setStyleSheet(styleQss);
}

void ScreenShotWindow::updateTranslationText() {
    mActionOpen->setText(
            QApplication::translate("ScreenShotWindow", "Open", nullptr));
    mActionSaveAs->setText(
            QApplication::translate("ScreenShotWindow", "Save As", nullptr));
    mActionShowInFolder->setText(QApplication::translate(
            "ScreenShotWindow", "Show in folder", nullptr));
    mActionDelete->setText(
            QApplication::translate("ScreenShotWindow", "Delete", nullptr));
}

void ScreenShotWindow::refreshImage() {
    QPixmap pixmap = this->mScreenshotImage;
    double screenRatio = pixmap.width() / pixmap.height();
    int newWidth = (int)(mCanvasSize.height() * screenRatio);

    auto factor = DpiAwareWindow::scaleFactor(this);
    QSize newSize(newWidth * factor.x(), mCanvasSize.height() * factor.y());
    pixmap = addRoundedBorder(newSize, pixmap, mBorderColor, mBorderWidth,
                              mBorderRadius);
    resize(newSize);
    mUi->labelShowImage->setPixmap(pixmap);
    update();
}

QPixmap ScreenShotWindow::addRoundedBorder(const QSize& targetSize,
                                           const QPixmap& originalPixmap,
                                           const QColor& borderColor,
                                           int borderWidth,
                                           int borderRadius) {
    QPixmap targetPixmap(targetSize);
    targetPixmap.fill(Qt::transparent);

    QPainter painter(&targetPixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath roundRectPath;
    roundRectPath.addRoundedRect(targetPixmap.rect(), borderRadius,
                                 borderRadius);
    painter.fillPath(roundRectPath, borderColor);

    QRect imageRect(targetPixmap.rect().adjusted(borderWidth, borderWidth,
                                                 -borderWidth, -borderWidth));
    int innerRadius = borderRadius - borderWidth;

    QPainterPath roundRectImagePath;
    roundRectImagePath.addRoundedRect(imageRect, innerRadius, innerRadius);
    painter.fillPath(roundRectImagePath, Qt::transparent);
    painter.setClipPath(roundRectImagePath);

    QSize pixmapSize =
            targetPixmap.size() - QSize(borderWidth, borderWidth) * 2;
    QPixmap scaledpixmap = originalPixmap.scaled(pixmapSize);
    painter.drawPixmap(imageRect, scaledpixmap);
    return targetPixmap;
}

bool ScreenShotWindow::eventFilter(QObject* watched, QEvent* event) {
    // When mouse press, mouse move, key press, or scroll event occurs,
    // the timer will be reset
    if (event->type() == QEvent::MouseMove ||
        event->type() == QEvent::MouseButtonPress ||
        event->type() == QEvent::KeyPress || event->type() == QEvent::Wheel) {
        mWatchdogTimer->start();
    }

    return QFrame::eventFilter(watched, event);
}

void ScreenShotWindow::contextMenuEvent(QContextMenuEvent* event) {
    Q_UNUSED(event)

    QPoint offset(16, 0);
    mContextMenu->exec(QCursor::pos() + offset);
}

void ScreenShotWindow::addContextMenuActions() {
    mContextMenu.reset(new QMenu(this));
    Qt::WindowFlags winFlags = mContextMenu->windowFlags() |
                               Qt::NoDropShadowWindowHint |
                               Qt::FramelessWindowHint;
    mContextMenu->setWindowFlags(winFlags);
    mContextMenu->setAttribute(Qt::WA_TranslucentBackground);

    mActionOpen = new QAction(tr("Open"), this);
    connect(mActionOpen, &QAction::triggered, this,
            &ScreenShotWindow::onImageOpen);
    mContextMenu->addAction(mActionOpen);

    mActionSaveAs = new QAction(tr("Save As"), this);
    mActionSaveAs->setShortcut(Qt::CTRL | Qt::Key_S);
    connect(mActionSaveAs, &QAction::triggered, this,
            &ScreenShotWindow::onImageSaveAs);
    mContextMenu->addAction(mActionSaveAs);

    mActionShowInFolder = new QAction(tr("Show in folder"), this);
    connect(mActionShowInFolder, &QAction::triggered, this,
            &ScreenShotWindow::onImageShowInFolder);
    mContextMenu->addAction(mActionShowInFolder);

    mActionDelete = new QAction("Delete", this);
    connect(mActionDelete, &QAction::triggered, this,
            &ScreenShotWindow::onImageDelete);
    mContextMenu->addAction(mActionDelete);
}

void ScreenShotWindow::onImageOpen() {
    const QString& fileName = this->mImageFilePath;
    const QUrl url =
            QUrl::fromLocalFile(QFileInfo(fileName).absoluteFilePath());
    QDesktopServices::openUrl(url);
}

void ScreenShotWindow::onImageSaveAs() {
    mWatchdogTimer->stop();

    QScopedPointer<QFileDialog> fileDialog(new QFileDialog());
    auto options = fileDialog->options() & ~QFileDialog::DontUseNativeDialog;
    fileDialog->setOptions(options | QFileDialog::DontConfirmOverwrite);
    fileDialog->setWindowTitle(tr("Save As"));
#if 0
    fileDialog->setLabelText(QFileDialog::Accept, tr("Save"));
    fileDialog->setLabelText(QFileDialog::Reject, tr("Cancel"));
    fileDialog->setLabelText(QFileDialog::LookIn, tr("Look in:"));
    fileDialog->setLabelText(QFileDialog::FileName, tr("File name:"));
    fileDialog->setLabelText(QFileDialog::FileType, tr("Files of type:"));
#endif
    fileDialog->setAcceptMode(QFileDialog::AcceptSave);
    fileDialog->setFileMode(QFileDialog::AnyFile);
    fileDialog->setViewMode(QFileDialog::Detail);
    fileDialog->setDirectory(mDefaultSavePath);
    fileDialog->setDefaultSuffix("png");
    fileDialog->setNameFilter(tr("Image Files (*.png)"));

    QFileInfo fileInfo(this->mImageFilePath);
    QString showFile =
            mDefaultSavePath + QDir::separator() + fileInfo.fileName();
    fileDialog->selectFile(showFile);

    if (fileDialog->exec() == QDialog::Accepted) {
        const QStringList& selectedFiles = fileDialog->selectedFiles();
        if (selectedFiles.size() > 0) {
            mDefaultSavePath = fileDialog->directory().path();
            const QString fileName = fileDialog->selectedFiles()[0];
            QImage image(this->mScreenshotImage.toImage());
            image.save(fileName);
        }
    }
    mWatchdogTimer->start();
}

void ScreenShotWindow::onImageShowInFolder() {
    QFileInfo fileInfo(this->mImageFilePath);
    if (fileInfo.exists()) {
        const QString absPath = fileInfo.absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(absPath));
    }
}

void ScreenShotWindow::onImageDelete() {
    QFile::remove(this->mImageFilePath);
    onHideWindow();
}

void ScreenShotWindow::onHideWindow() {
    this->hide();
    if (mContextMenu.get()) {
        mContextMenu->hide();
    }
}
