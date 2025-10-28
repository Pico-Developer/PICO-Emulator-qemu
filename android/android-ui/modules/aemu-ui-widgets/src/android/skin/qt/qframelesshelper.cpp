#include "qframelesshelper.h"

#include <QApplication>
#include <QMouseEvent>

QFramelessHelper::QFramelessHelper(QWidget* watched,
                                   bool resizable,
                                   QObject* parent)
    : QObject(parent), mTargetWindow(watched), mCanResize(resizable) {
    Qt::WindowFlags flags = mTargetWindow->windowFlags();
#ifdef Q_OS_WIN
    flags |= Qt::FramelessWindowHint | Qt::WindowMinimizeButtonHint;
#else
    flags &= ~(Qt::WindowMinMaxButtonsHint | Qt::Dialog);
    flags |= (Qt::FramelessWindowHint | Qt::Window);
#endif
    mTargetWindow->setWindowFlags(flags);
    mTargetWindow->setAttribute(Qt::WA_Hover, true);
    mTargetWindow->setMouseTracking(true);
    qApp->installEventFilter(this);

    mTargetTitlebar = nullptr;
    mCanMove = true;
    mIsDragging = false;
    mIsResizing = false;
    mBorderPadding = 2;
    mFrameSection = Qt::NoSection;
    mResizeStartPos = QPoint(0, 0);
    mDragStartPos = QPoint(0, 0);
    mWindowGeometry = mTargetWindow->geometry();
    mIsMaximized = false;
}

void QFramelessHelper::setTitleBar(QWidget* titleBar) {
    this->mTargetTitlebar = titleBar;
    this->mTargetTitlebar->installEventFilter(this);
}

void QFramelessHelper::setPadding(int padding) {
    this->mBorderPadding = padding;
}

void QFramelessHelper::setMovable(bool movable) {
    this->mCanMove = movable;
}

void QFramelessHelper::setResizable(bool resizable) {
    this->mCanResize = resizable;
}

void QFramelessHelper::showMinimized() {
    if (!mTargetWindow) {
        return;
    }

    mTargetWindow->showMinimized();
}

void QFramelessHelper::toggleMaximizedNormal() {
    mIsMaximized = !mIsMaximized;
    mCanResize = !mIsMaximized;
    emit maximizedChanged(mIsMaximized);
}

Qt::WindowFrameSection QFramelessHelper::edgeSection(const QPoint& pos) {
    QList<Qt::WindowFrameSection> sections = {
            Qt::NoSection,       Qt::LeftSection,       Qt::RightSection,
            Qt::TopSection,      Qt::BottomSection,     Qt::TopLeftSection,
            Qt::TopRightSection, Qt::BottomLeftSection, Qt::BottomRightSection};
            
    for (Qt::WindowFrameSection section : sections) {
        if (frameSection(pos, section)) {
            return section;
        }
    }
    return Qt::NoSection;
}

bool QFramelessHelper::frameSection(const QPoint& pos,
                                    Qt::WindowFrameSection edge) {
    QMargins margins(mBorderPadding, mBorderPadding, mBorderPadding,
                     mBorderPadding);
    QRect area = mTargetWindow->rect().marginsRemoved(margins);
    if (edge == Qt::NoSection) {
        return area.contains(pos);
    }
    if (edge == Qt::LeftSection || edge == Qt::TopLeftSection ||
        edge == Qt::BottomLeftSection) {
        area.adjust(-mBorderPadding * 2, 0, 0, 0);
    }
    if (edge == Qt::RightSection || edge == Qt::TopRightSection ||
        edge == Qt::BottomRightSection) {
        area.adjust(0, 0, mBorderPadding * 2, 0);
    }
    if (edge == Qt::TopSection || edge == Qt::TopLeftSection ||
        edge == Qt::TopRightSection) {
        area.adjust(0, -mBorderPadding * 2, 0, 0);
    }
    if (edge == Qt::BottomSection || edge == Qt::BottomLeftSection ||
        edge == Qt::BottomRightSection) {
        area.adjust(0, 0, 0, mBorderPadding * 2);
    }
    return area.contains(pos);
}

void QFramelessHelper::setCursorStyle(const QPoint& pos) {
    Qt::WindowFrameSection frameSection = edgeSection(pos);
    if (Qt::NoSection == frameSection) {
        mTargetWindow->setCursor(Qt::ArrowCursor);
    } else if (Qt::LeftSection == frameSection ||
               Qt::RightSection == frameSection) {
        mTargetWindow->setCursor(Qt::SizeHorCursor);
    } else if (Qt::TopSection == frameSection ||
               Qt::BottomSection == frameSection) {
        mTargetWindow->setCursor(Qt::SizeVerCursor);
    } else if (Qt::TopLeftSection == frameSection ||
               Qt::BottomRightSection == frameSection) {
        mTargetWindow->setCursor(Qt::SizeFDiagCursor);
    } else if (Qt::TopRightSection == frameSection ||
               Qt::BottomLeftSection == frameSection) {
        mTargetWindow->setCursor(Qt::SizeBDiagCursor);
    }
}

bool QFramelessHelper::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress) {
        QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton && mCanMove) {
            if (watched == mTargetWindow && mCanResize &&
                !frameSection(mouseEvent->pos())) {
                mResizeStartPos = mouseEvent->globalPos();
                mWindowGeometry = mTargetWindow->geometry();
                mFrameSection = edgeSection(mouseEvent->pos());
                mIsResizing = true;
            } else if (watched == mTargetTitlebar) {
                QPoint globalPos = mouseEvent->globalPos();
                QPoint localPos = mTargetTitlebar->mapFromGlobal(globalPos);
                QRect rect = mTargetTitlebar->rect().adjusted(5, 5, -5, -5);
                if (rect.contains(localPos)) {
                    QPoint topLeftPos =
                            mTargetWindow->frameGeometry().topLeft();
                    mDragStartPos = globalPos - topLeftPos;
                    mIsDragging = true;
                }
            }
        }
    } else if (event->type() == QEvent::MouseMove) {
        QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
        if (watched->isWindowType()) {
            setCursorStyle(mouseEvent->pos());
        }
        if (mouseEvent->buttons() & Qt::LeftButton) {
            if (watched->isWindowType() && mIsResizing) {
                QSize winSize = mWindowGeometry.size();
                QPoint topLeft = mWindowGeometry.topLeft();
                QPoint delta = mouseEvent->globalPos() - mResizeStartPos;
                if (mFrameSection == Qt::LeftSection) {
                    mTargetWindow->move(topLeft + QPoint(delta.x(), 0));
                    mTargetWindow->resize(winSize + QSize(-delta.x(), 0));
                } else if (mFrameSection == Qt::RightSection) {
                    mTargetWindow->resize(winSize + QSize(delta.x(), 0));
                } else if (mFrameSection == Qt::TopSection) {
                    mTargetWindow->resize(winSize + QSize(0, -delta.y()));
                    mTargetWindow->move(topLeft + QPoint(0, delta.y()));
                } else if (mFrameSection == Qt::BottomSection) {
                    mTargetWindow->resize(winSize + QSize(0, delta.y()));
                } else if (mFrameSection == Qt::TopLeftSection) {
                    mTargetWindow->resize(winSize +
                                          QSize(-delta.x(), -delta.y()));
                    mTargetWindow->move(topLeft + QPoint(delta.x(), delta.y()));
                } else if (mFrameSection == Qt::BottomRightSection) {
                    mTargetWindow->resize(winSize +
                                          QSize(delta.x(), delta.y()));
                } else if (mFrameSection == Qt::BottomLeftSection) {
                    mTargetWindow->resize(winSize +
                                          QSize(-delta.x(), delta.y()));
                    mTargetWindow->move(topLeft + QPoint(delta.x(), 0));
                } else if (mFrameSection == Qt::TopRightSection) {
                    mTargetWindow->resize(winSize +
                                          QSize(delta.x(), -delta.y()));
                    mTargetWindow->move(topLeft + QPoint(0, delta.y()));
                }
            } else if (mIsDragging) {
                mTargetWindow->move(mouseEvent->globalPos() - mDragStartPos);
                mWindowLastPos = mTargetWindow->geometry();
            }
        }
    } else if (event->type() == QEvent::MouseButtonRelease) {
        mIsDragging = false;
        mIsResizing = false;
    } else if (QEvent::KeyPress == event->type()) {
        return keyPressEvent(watched, event);
    } else if (event->type() == QEvent::Show) {
        return showEvent(watched, event);
    } else if (event->type() == QEvent::WindowStateChange) {
        return windowChangedEvent(watched, event);
    } else if (event->type() == QEvent::MouseButtonDblClick) {
        return mouseDoubleClick(watched, event);
    }
    return QObject::eventFilter(watched, event);
}

bool QFramelessHelper::windowChangedEvent(QObject* watched, QEvent* event) {
    if (watched != mTargetWindow) {
        return false;
    }

    return QObject::eventFilter(watched, event);
}

bool QFramelessHelper::showEvent(QObject* watched, QEvent* event) {
    if (watched == mTargetWindow) {
        mTargetWindow->setAttribute(Qt::WA_Mapped);
    }
    return QObject::eventFilter(watched, event);
}

bool QFramelessHelper::mouseDoubleClick(QObject* watched, QEvent* event) {
    if (watched == mTargetTitlebar) {
        toggleMaximizedNormal();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

bool QFramelessHelper::keyPressEvent(QObject* watched, QEvent* event) {
    return QObject::eventFilter(watched, event);
}
