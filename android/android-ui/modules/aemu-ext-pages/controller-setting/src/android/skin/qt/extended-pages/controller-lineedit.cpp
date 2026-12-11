// Copyright (C) 2026 ByteDance Ltd.
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "controller-lineedit.h"

#include <QGuiApplication>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QMetaObject>
#include <QVariant>

namespace {

void hideInputMethodPanel() {
    if (!qApp) {
        return;
    }
    if (auto* im = qApp->inputMethod()) {
        if (!im->isVisible()) {
            return;
        }
        im->hide();
        // Some platforms may re-show immediately; hide again in the next cycle.
        QMetaObject::invokeMethod(
                qApp,
                []() {
                    if (qApp && qApp->inputMethod()) {
                        if (!qApp->inputMethod()->isVisible()) {
                            return;
                        }
                        qApp->inputMethod()->hide();
                    }
                },
                Qt::QueuedConnection);
    }
}

bool shouldIgnoreModifierOnlyKey(int key) {
    return key == Qt::Key_Shift || key == Qt::Key_Alt ||
           key == Qt::Key_Control || key == Qt::Key_Meta;
}

bool shouldRejectCaptureKey(int key) {
    return shouldIgnoreModifierOnlyKey(key) || key == Qt::Key_Return ||
           key == Qt::Key_Enter || key == Qt::Key_Backspace ||
           ((Qt::Key_F1 <= key) && (Qt::Key_F12 >= key));
}

QString displayTextForKey(int key) {
    if (key == Qt::Key_Delete) {
        return QKeySequence(Qt::Key_Delete).toString(QKeySequence::NativeText);
    }
    return QKeySequence(key).toString(QKeySequence::NativeText);
}

}  // namespace

void ControllerLineEdit::mousePressEvent(QMouseEvent* event) {
    /** Be careful! When the edit box receives focus with each key press,
     *  it triggers a signal causing multiple pop-ups of external prompt
     *  message windows
     */
    if (!hasFocus()) {
        setFocus(Qt::MouseFocusReason);
    }

    QLineEdit::mousePressEvent(event);
}

void ControllerLineEdit::keyPressEvent(QKeyEvent* event) {
    /**
     * Qt::Key_Meta: corresponds to the Control（⌃）key On macOS
     * Qt::Key_Alt: corresponds to the Option（⌥）key On macOS
     * Qt::Key_Control: corresponds to the Command (⌘) key On macOS
     */
    if (event->isAutoRepeat()) {
        event->accept();
        return;
    }

    // Never show IME UI for this key-capture widget.
    hideInputMethodPanel();

    const int key = event->key();
    if (shouldRejectCaptureKey(key)) {
        event->accept();
        return;
    }

    if (key < Qt::Key_Space || key >= Qt::Key_unknown) {
        event->accept();
        return;
    }

    if (key == Qt::Key_Escape) {
        clearFocus();
        event->accept();
        return;
    }

    setText(displayTextForKey(key));
    emit editingFinished();
    event->accept();
}

void ControllerLineEdit::inputMethodEvent(QInputMethodEvent* event) {
    // ControllerLineEdit is a key-capture widget, not a text editor. Swallow
    // IME commits/preedit text so Chinese input methods cannot bypass the
    // keyPressEvent filter and insert composed characters.
    event->accept();
    hideInputMethodPanel();
}

void ControllerLineEdit::focusInEvent(QFocusEvent* event) {
    emit editFocusIn();
    QLineEdit::focusInEvent(event);
    hideInputMethodPanel();
}

QVariant ControllerLineEdit::inputMethodQuery(
        Qt::InputMethodQuery query) const {
    // Treat this widget as IME-disabled to prevent input panel / candidate UI.
    if (query == Qt::ImEnabled) {
        return false;
    }
    return QLineEdit::inputMethodQuery(query);
}
