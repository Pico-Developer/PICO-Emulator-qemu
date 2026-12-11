/*
 * QFramelessHelper implementation for custom frameless window move, resize, and
 * maximize handling
 *
 * Copyright 2026 ByteDance Ltd. All rights reserved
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

#include "qframelesshelper.h"

#include <QAbstractButton>
#include <QApplication>
#include <QChildEvent>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QScreen>
#include <algorithm>
#include <vector>

namespace {
constexpr char kFilterInstalledProp[] = "_fh_inst";
constexpr int kMinResizePaddingPx = 8;

Qt::CursorShape cursorShapeForSection(Qt::WindowFrameSection section) {
    switch (section) {
        case Qt::LeftSection:
        case Qt::RightSection:
            return Qt::SizeHorCursor;
        case Qt::TopSection:
        case Qt::BottomSection:
            return Qt::SizeVerCursor;
        case Qt::TopLeftSection:
        case Qt::BottomRightSection:
            return Qt::SizeFDiagCursor;
        case Qt::TopRightSection:
        case Qt::BottomLeftSection:
            return Qt::SizeBDiagCursor;
        default:
            return Qt::ArrowCursor;
    }
}
}  // namespace

QFramelessHelper::QFramelessHelper(QWidget* watched,
                                   bool resizable,
                                   QObject* parent)
    : QObject(parent), target_window_(watched), resizable_(resizable) {
    if (!target_window_) {
        return;
    }

    Qt::WindowFlags flags = target_window_->windowFlags();
#ifdef Q_OS_WIN
    flags |= Qt::FramelessWindowHint | Qt::WindowMinimizeButtonHint;
#else
    flags &= ~(Qt::WindowMinMaxButtonsHint | Qt::Dialog);
    flags |= (Qt::FramelessWindowHint | Qt::Window);
#endif
    target_window_->setWindowFlags(flags);
    target_window_->setAttribute(Qt::WA_Hover, true);
    installOnWidgetTree(target_window_);
    window_geometry_ = target_window_->geometry();
}

QFramelessHelper::~QFramelessHelper() {
    clearResizeCursor();
    if (target_titlebar_) {
        target_titlebar_->removeEventFilter(this);
    }
}

void QFramelessHelper::installOnWidgetTree(QWidget* root) {
    if (!root) {
        return;
    }

    // Track the full widget tree so title-bar hit testing still works when
    // mouse events arrive through nested child widgets.
    std::vector<QWidget*> stack;
    stack.push_back(root);

    while (!stack.empty()) {
        QWidget* w = stack.back();
        stack.pop_back();
        if (!w) {
            continue;
        }

        w->setMouseTracking(true);
        if (!w->property(kFilterInstalledProp).toBool()) {
            w->setProperty(kFilterInstalledProp, true);
            w->installEventFilter(this);
        }

        const auto& children = w->children();
        for (QObject* child : children) {
            if (child && child->isWidgetType()) {
                stack.push_back(static_cast<QWidget*>(child));
            }
        }
    }
}

void QFramelessHelper::handleChildAdded(QChildEvent* childEvent) {
    if (!childEvent || !childEvent->child() ||
        !childEvent->child()->isWidgetType()) {
        return;
    }
    installOnWidgetTree(static_cast<QWidget*>(childEvent->child()));
}

void QFramelessHelper::setTitleBar(QWidget* titleBar) {
    if (target_titlebar_ == titleBar) {
        return;
    }
    if (target_titlebar_) {
        target_titlebar_->removeEventFilter(this);
    }
    target_titlebar_ = titleBar;
    if (target_titlebar_) {
        target_titlebar_->installEventFilter(this);
    }
}

void QFramelessHelper::setPadding(int padding) {
    border_padding_ = std::max(padding, 0);
}

void QFramelessHelper::setMovable(bool movable) {
    can_move_ = movable;
}

void QFramelessHelper::setResizable(bool resizable) {
    resizable_ = resizable;
    if (!resizable_) {
        clearResizeCursor();
    }
}

void QFramelessHelper::showMinimized() {
    if (target_window_) {
        target_window_->showMinimized();
    }
}

bool QFramelessHelper::isWindowMaximized() const {
    return is_maximized_;
}

void QFramelessHelper::toggleMaximizedNormal() {
    if (!target_window_) {
        return;
    }

    // The helper only owns interaction state. The container window performs
    // the actual maximize/restore transition after receiving the signal.
    is_maximized_ = !is_maximized_;
    if (is_maximized_) {
        is_dragging_ = false;
        is_resizing_ = false;
        clearResizeCursor();
    }
    emit maximizedChanged(is_maximized_);
}

Qt::WindowFrameSection QFramelessHelper::edgeSection(const QPoint& pos) const {
    if (!target_window_) {
        return Qt::NoSection;
    }

    const int padding = std::max(border_padding_, kMinResizePaddingPx);
    const QRect r = target_window_->rect();
    const int w = r.width();
    const int h = r.height();
    if (w <= 0 || h <= 0) {
        return Qt::NoSection;
    }

    const bool left = pos.x() >= 0 && pos.x() < padding;
    const bool right = pos.x() >= w - padding && pos.x() < w;
    const bool top = pos.y() >= 0 && pos.y() < padding;
    const bool bottom = pos.y() >= h - padding && pos.y() < h;

    if (left && top) {
        return Qt::TopLeftSection;
    }
    if (right && top) {
        return Qt::TopRightSection;
    }
    if (left && bottom) {
        return Qt::BottomLeftSection;
    }
    if (right && bottom) {
        return Qt::BottomRightSection;
    }
    if (left) {
        return Qt::LeftSection;
    }
    if (right) {
        return Qt::RightSection;
    }
    if (top) {
        return Qt::TopSection;
    }
    if (bottom) {
        return Qt::BottomSection;
    }
    return Qt::NoSection;
}

bool QFramelessHelper::isTitleBarArea(const QWidget* watchedWidget) const {
    if (!target_titlebar_ || !watchedWidget) {
        return false;
    }
    if (watchedWidget == target_titlebar_) {
        return true;
    }

    const QWidget* w = watchedWidget;
    while (w && w != target_window_) {
        if (w == target_titlebar_) {
            return true;
        }
        w = w->parentWidget();
    }
    return false;
}

bool QFramelessHelper::isTitleBarButton(const QWidget* watchedWidget) const {
    const QWidget* w = watchedWidget;
    while (w && w != target_window_) {
        if (qobject_cast<const QAbstractButton*>(w)) {
            return true;
        }
        w = w->parentWidget();
    }
    return false;
}

void QFramelessHelper::beginDrag(const QPoint& globalPos) {
    if (!target_window_) {
        return;
    }
    drag_offset_ = globalPos - target_window_->frameGeometry().topLeft();
    is_dragging_ = true;
}

void QFramelessHelper::applyDrag(const QPoint& globalPos) {
    if (!target_window_) {
        return;
    }
    const QPoint desiredTopLeft = globalPos - drag_offset_;
    target_window_->move(clampTopLeftToScreen(desiredTopLeft, globalPos));
}

void QFramelessHelper::beginResize(const QPoint& globalPos,
                                   Qt::WindowFrameSection section,
                                   QWidget* cursorOwner) {
    if (!target_window_) {
        return;
    }
    resize_start_pos_ = globalPos;
    window_geometry_ = target_window_->geometry();
    resize_section_ = section;
    is_resizing_ = true;
    setResizeCursor(resize_section_, cursorOwner);
}

void QFramelessHelper::applyResize(const QPoint& globalPos) {
    if (!target_window_ || resize_section_ == Qt::NoSection) {
        return;
    }

    const QSize startSize = window_geometry_.size();
    const QPoint startTopLeft = window_geometry_.topLeft();
    const QPoint delta = globalPos - resize_start_pos_;
    const QSize minSize = target_window_->minimumSize();
    const QSize maxSize = target_window_->maximumSize();

    auto boundedWidth = [&](int width) {
        return std::clamp(width, minSize.width(), maxSize.width());
    };
    auto boundedHeight = [&](int height) {
        return std::clamp(height, minSize.height(), maxSize.height());
    };
    auto leftDeltaForWidth = [&](int width) {
        return startSize.width() - width;
    };
    auto topDeltaForHeight = [&](int height) {
        return startSize.height() - height;
    };

    switch (resize_section_) {
        case Qt::LeftSection: {
            const int width = boundedWidth(startSize.width() - delta.x());
            target_window_->resize(width, startSize.height());
            target_window_->move(startTopLeft + QPoint(leftDeltaForWidth(width), 0));
            break;
        }
        case Qt::RightSection: {
            const int width = boundedWidth(startSize.width() + delta.x());
            target_window_->resize(width, startSize.height());
            break;
        }
        case Qt::TopSection: {
            const int height = boundedHeight(startSize.height() - delta.y());
            target_window_->resize(startSize.width(), height);
            target_window_->move(startTopLeft + QPoint(0, topDeltaForHeight(height)));
            break;
        }
        case Qt::BottomSection: {
            const int height = boundedHeight(startSize.height() + delta.y());
            target_window_->resize(startSize.width(), height);
            break;
        }
        case Qt::TopLeftSection: {
            const int width = boundedWidth(startSize.width() - delta.x());
            const int height = boundedHeight(startSize.height() - delta.y());
            target_window_->resize(width, height);
            target_window_->move(startTopLeft + QPoint(leftDeltaForWidth(width),
                                                       topDeltaForHeight(height)));
            break;
        }
        case Qt::TopRightSection: {
            const int width = boundedWidth(startSize.width() + delta.x());
            const int height = boundedHeight(startSize.height() - delta.y());
            target_window_->resize(width, height);
            target_window_->move(startTopLeft + QPoint(0, topDeltaForHeight(height)));
            break;
        }
        case Qt::BottomLeftSection: {
            const int width = boundedWidth(startSize.width() - delta.x());
            const int height = boundedHeight(startSize.height() + delta.y());
            target_window_->resize(width, height);
            target_window_->move(startTopLeft + QPoint(leftDeltaForWidth(width), 0));
            break;
        }
        case Qt::BottomRightSection: {
            const int width = boundedWidth(startSize.width() + delta.x());
            const int height = boundedHeight(startSize.height() + delta.y());
            target_window_->resize(width, height);
            break;
        }
        default:
            break;
    }
}

void QFramelessHelper::clearResizeCursor() {
    if (cursor_owner_) {
        cursor_owner_->unsetCursor();
    }
    cursor_owner_ = nullptr;
    cursor_shape_ = Qt::ArrowCursor;
}

void QFramelessHelper::setResizeCursor(Qt::WindowFrameSection section,
                                       QWidget* cursorOwner) {
    // Keep cursor changes scoped to the hovered widget/window instead of using
    // QApplication::setOverrideCursor(), which is global and can leak across
    // unrelated windows if not perfectly balanced.
    const Qt::CursorShape shape = cursorShapeForSection(section);
    if (shape == Qt::ArrowCursor) {
        clearResizeCursor();
        return;
    }

    QWidget* owner = cursorOwner ? cursorOwner : target_window_.data();
    if (!owner) {
        clearResizeCursor();
        return;
    }

    if (cursor_owner_ && cursor_owner_ != owner) {
        cursor_owner_->unsetCursor();
    }

    if (cursor_owner_ != owner || cursor_shape_ != shape) {
        owner->setCursor(shape);
        cursor_owner_ = owner;
        cursor_shape_ = shape;
    }
}

void QFramelessHelper::updateResizeCursor(const QPoint& posInWindow,
                                          QWidget* cursorOwner) {
    if (!resizable_ || isWindowMaximized()) {
        clearResizeCursor();
        return;
    }
    setResizeCursor(edgeSection(posInWindow), cursorOwner);
}

void QFramelessHelper::restoreFromMaximizedForDrag(const QPoint& globalPos) {
    if (!target_window_) {
        return;
    }

    const QRect maximizedFrame = target_window_->frameGeometry();
    toggleMaximizedNormal();
    if (!target_window_) {
        return;
    }

    const QRect restoredFrame = target_window_->frameGeometry();
    if (!maximizedFrame.isValid() || !restoredFrame.isValid() ||
        maximizedFrame.width() <= 0 || restoredFrame.width() <= 0) {
        return;
    }

    // Match Windows' "restore on drag": keep the mouse position stable while
    // shrinking the window around it horizontally.
    const qreal rx =
            std::clamp((globalPos.x() - maximizedFrame.left()) /
                               static_cast<qreal>(maximizedFrame.width()),
                       0.0, 1.0);
    const int newLeft =
            globalPos.x() - static_cast<int>(rx * restoredFrame.width());
    const int newTop = maximizedFrame.top();
    const QPoint desiredTopLeft(newLeft, newTop);
    target_window_->move(clampTopLeftToScreen(desiredTopLeft, globalPos));
}

QPoint QFramelessHelper::clampTopLeftToScreen(const QPoint& desiredTopLeft,
                                              const QPoint& globalPos) const {
    if (!target_window_) {
        return desiredTopLeft;
    }

    QScreen* cursorScreen = QGuiApplication::screenAt(globalPos);
    if (!cursorScreen) {
        cursorScreen = target_window_->screen();
    }
    if (!cursorScreen) {
        return desiredTopLeft;
    }

    // Keep the window frame on the current screen. This intentionally prevents
    // dragging the same window across multiple screens at once.
    const QRect avail = cursorScreen->availableGeometry();
    if (!avail.isValid()) {
        return desiredTopLeft;
    }

    const QSize size = target_window_->frameGeometry().size();
    int minX = avail.left();
    int maxX = avail.right() - size.width() + 1;
    int minY = avail.top();
    int maxY = avail.bottom() - size.height() + 1;

    if (maxX < minX) {
        minX = avail.left();
        maxX = avail.left();
    }
    if (maxY < minY) {
        minY = avail.top();
        maxY = avail.top();
    }

    return QPoint(std::clamp(desiredTopLeft.x(), minX, maxX),
                  std::clamp(desiredTopLeft.y(), minY, maxY));
}

bool QFramelessHelper::eventFilter(QObject* watched, QEvent* event) {
    if (!target_window_) {
        return QObject::eventFilter(watched, event);
    }

    QWidget* watchedWidget = qobject_cast<QWidget*>(watched);
    if (!watchedWidget) {
        return QObject::eventFilter(watched, event);
    }

    if (watchedWidget != target_window_ &&
        !target_window_->isAncestorOf(watchedWidget)) {
        return QObject::eventFilter(watched, event);
    }

    switch (event->type()) {
        case QEvent::ChildAdded:
            handleChildAdded(static_cast<QChildEvent*>(event));
            break;

        case QEvent::MouseButtonPress: {
            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            if (mouseEvent->button() != Qt::LeftButton) {
                break;
            }

            const QPoint globalPos = mouseEvent->globalPos();
            const QPoint posInWindow = target_window_->mapFromGlobal(globalPos);
            const bool isMaximized = isWindowMaximized();

            const Qt::WindowFrameSection section =
                    (resizable_ && !isMaximized) ? edgeSection(posInWindow)
                                                 : Qt::NoSection;

            if (!is_resizing_ && can_move_ && isTitleBarArea(watchedWidget) &&
                !isTitleBarButton(watchedWidget) && target_titlebar_) {
                const QPoint localPos =
                        target_titlebar_->mapFromGlobal(globalPos);
                if (target_titlebar_->rect().contains(localPos)) {
                    if (isMaximized) {
                        pending_maximized_drag_ = true;
                        pending_maximized_drag_start_pos_ = globalPos;
                        mouseEvent->accept();
                        return true;
                    }
                    if (section != Qt::TopLeftSection &&
                        section != Qt::TopRightSection) {
                        beginDrag(globalPos);
                        break;
                    }
                }
            }

            if (section != Qt::NoSection) {
                beginResize(globalPos, section, watchedWidget);
                mouseEvent->accept();
                return true;
            }
            break;
        }

        case QEvent::MouseMove: {
            auto* mouseEvent = static_cast<QMouseEvent*>(event);
            const QPoint globalPos = mouseEvent->globalPos();
            const QPoint posInWindow = target_window_->mapFromGlobal(globalPos);

            if (!is_resizing_ && !is_dragging_) {
                updateResizeCursor(posInWindow, watchedWidget);
            }

            if (!(mouseEvent->buttons() & Qt::LeftButton)) {
                break;
            }

            if (pending_maximized_drag_) {
                const int dist = (globalPos - pending_maximized_drag_start_pos_)
                                         .manhattanLength();
                if (dist >= QApplication::startDragDistance()) {
                    // Restore first, then continue dragging from the restored
                    // frame so the pointer remains attached to the title bar.
                    pending_maximized_drag_ = false;
                    restoreFromMaximizedForDrag(globalPos);
                    beginDrag(globalPos);
                    applyDrag(globalPos);
                    mouseEvent->accept();
                    return true;
                }
                break;
            }

            if (is_resizing_) {
                setResizeCursor(resize_section_, watchedWidget);
                applyResize(globalPos);
            } else if (is_dragging_) {
                applyDrag(globalPos);
            }
            break;
        }

        case QEvent::MouseButtonRelease:
            pending_maximized_drag_ = false;
            is_dragging_ = false;
            is_resizing_ = false;
            resize_section_ = Qt::NoSection;
            clearResizeCursor();
            break;

        case QEvent::Leave:
            if (watched == target_window_) {
                clearResizeCursor();
            }
            break;

        case QEvent::MouseButtonDblClick:
            pending_maximized_drag_ = false;
            if (isTitleBarArea(watchedWidget) &&
                !isTitleBarButton(watchedWidget)) {
                toggleMaximizedNormal();
                return true;
            }
            break;

        case QEvent::Show:
            if (watched == target_window_) {
                target_window_->setAttribute(Qt::WA_Mapped);
            }
            break;

        default:
            break;
    }

    return QObject::eventFilter(watched, event);
}
