#pragma once

#include <QWidget>

class QFramelessHelper : public QObject
{
    Q_OBJECT
public:
    explicit QFramelessHelper(QWidget *watched, bool resizable = true, QObject *parent = nullptr);

    void setTitleBar(QWidget *titleBar);
    void setPadding(int padding);
    void setMovable(bool movable);
    void setResizable(bool resizable);

public slots:
    void showMinimized();
    void toggleMaximizedNormal();

signals:
    void maximizedChanged(bool);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool windowChangedEvent(QObject *watched, QEvent *event);
    bool showEvent(QObject *watched, QEvent *event);
    bool mouseDoubleClick(QObject *watched, QEvent *event);
    bool keyPressEvent(QObject *watched, QEvent *event);

private:
    Qt::WindowFrameSection edgeSection(const QPoint &pos);
    bool frameSection(const QPoint &pos, Qt::WindowFrameSection edge = Qt::NoSection);
    void setCursorStyle(const QPoint &pos);

private:
    QWidget *mTargetWindow;
    QWidget *mTargetTitlebar;

    bool mCanMove;
    bool mCanResize;
    bool mIsDragging;
    bool mIsResizing;
    int mBorderPadding;
    Qt::WindowFrameSection mFrameSection;
    QPoint mResizeStartPos;
    QPoint mDragStartPos;
    QRect mWindowGeometry;

    bool mIsMaximized;
    QRect mWindowLastPos;
};
