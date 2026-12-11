/*
 * QFramelessHelper for custom frameless window move, resize, and maximize
 * handling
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

#pragma once

#include <QObject>
#include <QPointer>
#include <QWidget>

class QChildEvent;
class QEvent;
class QFramelessHelper : public QObject {
    Q_OBJECT
public:
    explicit QFramelessHelper(QWidget* watched,
                              bool resizable = true,
                              QObject* parent = nullptr);
    ~QFramelessHelper() override;

    void setTitleBar(QWidget* titleBar);
    void setPadding(int padding);
    void setMovable(bool movable);
    void setResizable(bool resizable);

public slots:
    void showMinimized();
    void toggleMaximizedNormal();

signals:
    void maximizedChanged(bool);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void installOnWidgetTree(QWidget* root);
    void handleChildAdded(QChildEvent* childEvent);

    bool isWindowMaximized() const;
    Qt::WindowFrameSection edgeSection(const QPoint& pos) const;
    bool isTitleBarArea(const QWidget* watchedWidget) const;
    bool isTitleBarButton(const QWidget* watchedWidget) const;

    void beginDrag(const QPoint& globalPos);
    void applyDrag(const QPoint& globalPos);

    void beginResize(const QPoint& globalPos,
                     Qt::WindowFrameSection section,
                     QWidget* cursorOwner);
    void applyResize(const QPoint& globalPos);

    void updateResizeCursor(const QPoint& posInWindow, QWidget* cursorOwner);
    void setResizeCursor(Qt::WindowFrameSection section, QWidget* cursorOwner);
    void clearResizeCursor();

    void restoreFromMaximizedForDrag(const QPoint& globalPos);
    QPoint clampTopLeftToScreen(const QPoint& desiredTopLeft,
                                const QPoint& globalPos) const;

private:
    QPointer<QWidget> target_window_;
    QPointer<QWidget> target_titlebar_;

    bool can_move_ = true;
    bool resizable_ = true;
    bool is_dragging_ = false;
    bool is_resizing_ = false;
    bool is_maximized_ = false;

    int border_padding_ = 2;
    Qt::WindowFrameSection resize_section_ = Qt::NoSection;
    QPoint resize_start_pos_;
    QPoint drag_offset_;
    QRect window_geometry_;

    bool pending_maximized_drag_ = false;
    QPoint pending_maximized_drag_start_pos_;

    QPointer<QWidget> cursor_owner_;
    Qt::CursorShape cursor_shape_ = Qt::ArrowCursor;
};
