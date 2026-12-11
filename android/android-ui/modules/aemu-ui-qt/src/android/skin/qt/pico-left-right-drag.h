/*
 * PicoLeftRightDrag manages left/right mouse button drag pinning state and
 * position resolution shared by controller and eye-hand simulators.
 *
 * Copyright (c) 2025 ByteDance Ltd. All rights reserved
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

#include <QEvent>
#include <QPoint>

enum class LeftRightDragTransition {
    None,
    EnterPinned,
    LeavePinned,
};

struct LeftRightDragUpdateResult {
    bool isLeftRelease = false;
    bool isLeftMouseEvent = false;
    bool shouldHandleOutsideControllerMode = false;
    LeftRightDragTransition transition = LeftRightDragTransition::None;
};

struct LeftRightDragContext {
    bool pinned = false;
    QPoint pinnedPos;
    QPoint offset;
    QPoint lastInWindowMousePos;
    bool hasLastInWindowMousePos = false;

    void updateLastInWindowMousePos(const QPoint& mousePos,
                                    int windowWidth,
                                    int windowHeight) {
        if (windowWidth <= 0 || windowHeight <= 0) {
            return;
        }
        if (mousePos.x() < 0 || mousePos.y() < 0 ||
            mousePos.x() >= windowWidth || mousePos.y() >= windowHeight) {
            return;
        }
        lastInWindowMousePos = mousePos;
        hasLastInWindowMousePos = true;
    }

    QPoint anchorRawPos(const QPoint& mousePos) const {
        return hasLastInWindowMousePos ? lastInWindowMousePos : mousePos;
    }

    bool isPinned() const { return pinned; }

    void enterPinned(const QPoint& mousePos) {
        pinnedPos = anchorRawPos(mousePos) + offset;
        pinned = true;
    }

    void leavePinned(const QPoint& mousePos) {
        offset = pinnedPos - mousePos;
        pinned = false;
    }

    void clear() {
        pinned = false;
        offset = QPoint();
    }

    QPoint resolvePos(const QPoint& mousePos) const {
        return pinned ? pinnedPos : mousePos + offset;
    }

    LeftRightDragUpdateResult updateState(
            const QPoint& mousePos,
            QEvent::Type eventType,
            Qt::MouseButton eventButton,
            Qt::MouseButtons pressedButtons,
            int windowWidth,
            int windowHeight) {
        updateLastInWindowMousePos(mousePos, windowWidth, windowHeight);

        const bool isLeftButtonDown =
                (pressedButtons & Qt::LeftButton) == Qt::LeftButton;
        const bool isRightButtonDown =
                (pressedButtons & Qt::RightButton) == Qt::RightButton;
        const bool isLeftButtonReleaseEvent =
                eventType == QEvent::MouseButtonRelease &&
                eventButton == Qt::LeftButton;
        const bool leftMouseEvent =
                eventButton == Qt::LeftButton ||
                (eventType == QEvent::MouseMove && isLeftButtonDown);

        LeftRightDragUpdateResult result;
        result.isLeftRelease = isLeftButtonReleaseEvent;
        result.isLeftMouseEvent = leftMouseEvent;
        result.shouldHandleOutsideControllerMode =
                (isLeftButtonDown && isRightButtonDown) ||
                (isLeftButtonReleaseEvent && isRightButtonDown);

        if (isLeftButtonDown && isRightButtonDown && !pinned) {
            enterPinned(mousePos);
            result.transition = LeftRightDragTransition::EnterPinned;
        } else if (eventType == QEvent::MouseButtonRelease &&
                   eventButton == Qt::RightButton && isLeftButtonDown &&
                   pinned) {
            leavePinned(mousePos);
            result.transition = LeftRightDragTransition::LeavePinned;
        } else if (!isLeftButtonDown && !isLeftButtonReleaseEvent) {
            clear();
        } else if ((eventType == QEvent::MouseButtonPress ||
                    eventType == QEvent::MouseButtonDblClick) &&
                   eventButton == Qt::LeftButton && !isRightButtonDown) {
            offset = QPoint();
        }

        return result;
    }
};
