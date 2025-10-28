#ifndef __SCREENSHOTWINDOW_H__
#define __SCREENSHOTWINDOW_H__

#include <QFrame>
#include <QMenu>
#include <QPixmap>
#include <QScopedPointer>
#include <QTimer>

QT_BEGIN_NAMESPACE
namespace Ui {
class ScreenShotWindow;
}
QT_END_NAMESPACE

class ScreenShotWindow : public QFrame {
    Q_OBJECT
    Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor)
    Q_PROPERTY(int borderWidth READ borderWidth WRITE setBorderWidth)
    Q_PROPERTY(int borderRadius READ borderRadius WRITE setBorderRadius)

public:
    ScreenShotWindow(QWidget* parent = nullptr);
    ~ScreenShotWindow();

    QColor borderColor() const;
    void setBorderColor(const QColor &color);

    int borderWidth() const;
    void setBorderWidth(int width);

    int borderRadius() const;
    void setBorderRadius(int radius);

public slots:
    void setImageFilePath(const QString& filename);
    void setDefaultSavePath(const QString& path);
    void updateTheme(const QString& styleQss);
    void updateTranslationText();

private:
    void refreshImage();
    QPixmap addRoundedBorder(const QSize& targetSize,
                             const QPixmap& originalPixmap,
                             const QColor& borderColor,
                             int borderWidth,
                             int borderRadius);

    virtual bool eventFilter(QObject* watched, QEvent* event) override;
    virtual void contextMenuEvent(QContextMenuEvent* event) override;
    void addContextMenuActions();

private slots:
    void onImageOpen();
    void onImageSaveAs();
    void onImageShowInFolder();
    void onImageDelete();

    void onHideWindow();

private:
    Ui::ScreenShotWindow* mUi;

    int mBorderWidth;
    int mBorderRadius;
    QColor mBorderColor;

    QSize mCanvasSize{308, 233};
    QPixmap mScreenshotImage;
    QString mImageFilePath;
    QString mDefaultSavePath;

    QScopedPointer<QMenu> mContextMenu;
    QAction* mActionOpen;
    QAction* mActionSaveAs;
    QAction* mActionShowInFolder;
    QAction* mActionDelete;

    QScopedPointer<QTimer> mWatchdogTimer;
};

#endif  // !__SCREENSHOTWINDOW_H__
