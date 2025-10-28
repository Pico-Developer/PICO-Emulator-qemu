#include "controller-lineedit.h"

void ControllerLineEdit::mousePressEvent(QMouseEvent* event) {
    /** Be careful! When the edit box receives focus with each key press,
     *  it triggers a signal causing multiple pop-ups of external prompt
     *  message windows
     */
    if (!hasFocus()) {
        setFocus();
    }

    QLineEdit::mousePressEvent(event);
}

void ControllerLineEdit::keyPressEvent(QKeyEvent* event) {
    /**
     * Qt::Key_Meta: corresponds to the Control（⌃）key On macOS
     * Qt::Key_Alt: corresponds to the Option（⌥）key On macOS
     * Qt::Key_Control: corresponds to the Command (⌘) key On macOS
     */
    if (Qt::Key_Shift == event->key() || Qt::Key_Alt == event->key() ||
        Qt::Key_Control == event->key() || Qt::Key_Return == event->key() ||
        Qt::Key_Enter == event->key() || Qt::Key_Meta == event->key() ||
        Qt::Key_Delete == event->key() || Qt::Key_Backspace == event->key() ||
        (Qt::Key_F1 <= event->key()) && (Qt::Key_F12 >= event->key())) {
        event->ignore();
        return;
    }

    if (event->key() < Qt::Key_Space || event->key() >= Qt::Key_unknown) {
        event->ignore();
        return;
    }

    /** Special do something for show */
    if (event->key() == Qt::Key_Escape) {
        clearFocus();
    } else if (event->key() == Qt::Key_Delete) {
        setText("Delete");
    } else {
        setText(QKeySequence(event->key()).toString());
    }

    emit editingFinished();
    event->ignore();
}

void ControllerLineEdit::focusInEvent(QFocusEvent* event) {
    emit editFocusIn();
    QLineEdit::focusInEvent(event);
}
