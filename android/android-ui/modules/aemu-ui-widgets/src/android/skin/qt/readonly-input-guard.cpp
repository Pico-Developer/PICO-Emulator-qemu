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

#include "android/skin/qt/readonly-input-guard.h"

#include <QApplication>
#include <QChildEvent>
#include <QEvent>
#include <QInputMethod>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QWidget>

#include <unordered_map>
#include <unordered_set>

namespace {

class ReadOnlyInputGuard final : public QObject {
public:
    static ReadOnlyInputGuard* instance() {
        static auto* const kInstance = new ReadOnlyInputGuard(qApp);
        return kInstance;
    }

    void install(QObject* root, ReadOnlyInputGuardOptions options) {
        if (!root) {
            return;
        }
        installRecursively(root, options.strongImeSuppressionWhenReadOnly,
                           options.blockDropsWhenReadOnly);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        // Cleanup bookkeeping on destruction to avoid stale pointers.
        if (event->type() == QEvent::Destroy) {
            mObservedObjects.erase(watched);
            mProtectedEditors.erase(watched);
            mEditorState.erase(watched);
            mStrongObjects.erase(watched);
            mBlockDropsObjects.erase(watched);
            return QObject::eventFilter(watched, event);
        }

        // Auto-attach to dynamically created children.
        if (event->type() == QEvent::ChildAdded) {
            auto* childEvent = static_cast<QChildEvent*>(event);
            if (QObject* child = childEvent->child()) {
                installRecursively(child,
                                   getStrongMode(watched),
                                   getBlockDropsMode(watched));
            }
        }

        // Keep behavior aligned with Qt's dynamic toggling: when a widget changes
        // readOnly state, re-apply or restore attributes.
        if (isProtectedEditor(watched) && event->type() == QEvent::ReadOnlyChange) {
            updateEditorAttributes(watched);
        }

        if (!(isProtectedEditor(watched) && isReadOnlyEditor(watched))) {
            return QObject::eventFilter(watched, event);
        }

        switch (event->type()) {
            case QEvent::FocusIn:
                if (getStrongMode(watched)) {
                    hideInputMethodPanel();
                }
                break;
            case QEvent::InputMethod:
                hideInputMethodPanel();
                return true;
            case QEvent::Drop:
                if (getBlockDropsMode(watched)) {
                    return true;
                }
                break;
            case QEvent::ShortcutOverride:
            case QEvent::KeyPress:
                return handleReadOnlyKeyPress(watched,
                                              static_cast<QKeyEvent*>(event));
            default:
                break;
        }

        return QObject::eventFilter(watched, event);
    }

private:
    explicit ReadOnlyInputGuard(QObject* parent) : QObject(parent) {}

    struct EditorState {
        bool saved = false;
        bool waInputMethodEnabled = false;
        bool acceptDrops = false;
    };

    void installRecursively(QObject* object, bool strong, bool blockDrops) {
        if (!object) {
            return;
        }

        // If already observed, upgrade strong mode if needed and ensure editor
        // attributes are up-to-date.
        if (mObservedObjects.count(object)) {
            if (strong && !getStrongMode(object)) {
                setStrongMode(object, true);
                for (QObject* child : object->children()) {
                    installRecursively(child, true, getBlockDropsMode(object));
                }
            }
            if (blockDrops && !getBlockDropsMode(object)) {
                setBlockDropsMode(object, true);
                for (QObject* child : object->children()) {
                    installRecursively(child, getStrongMode(object), true);
                }
            }
            if (isProtectedEditor(object)) {
                updateEditorAttributes(object);
            }
            return;
        }

        mObservedObjects.insert(object);
        setStrongMode(object, strong);
        setBlockDropsMode(object, blockDrops);
        object->installEventFilter(this);

        if (isProtectedEditor(object)) {
            installOnSupportedEditor(object);
        }

        for (QObject* child : object->children()) {
            installRecursively(child, strong, blockDrops);
        }
    }

    void installOnSupportedEditor(QObject* object) {
        if (mProtectedEditors.count(object)) {
            return;
        }
        mProtectedEditors.insert(object);
        saveEditorStateIfNeeded(object);
        updateEditorAttributes(object);
    }

    void saveEditorStateIfNeeded(QObject* object) {
        auto* widget = qobject_cast<QWidget*>(object);
        if (!widget) {
            return;
        }
        auto& state = mEditorState[object];
        if (state.saved) {
            return;
        }
        state.saved = true;
        state.waInputMethodEnabled = widget->testAttribute(Qt::WA_InputMethodEnabled);
        state.acceptDrops = widget->acceptDrops();
    }

    void updateEditorAttributes(QObject* object) {
        auto* widget = qobject_cast<QWidget*>(object);
        if (!widget) {
            return;
        }

        const bool readOnly = isReadOnlyEditor(object);

        auto it = mEditorState.find(object);
        if (it == mEditorState.end()) {
            saveEditorStateIfNeeded(object);
            it = mEditorState.find(object);
        }

        if (readOnly) {
            widget->setAttribute(Qt::WA_InputMethodEnabled, false);
        } else if (it != mEditorState.end() && it->second.saved) {
            // Restore original behavior when editor is toggled back to editable.
            widget->setAttribute(Qt::WA_InputMethodEnabled,
                                 it->second.waInputMethodEnabled);
            widget->setAcceptDrops(it->second.acceptDrops);
        }
    }

    static bool isProtectedEditor(QObject* object) {
        return qobject_cast<QLineEdit*>(object) ||
               qobject_cast<QTextEdit*>(object) ||
               qobject_cast<QPlainTextEdit*>(object);
    }

    static bool isReadOnlyEditor(QObject* object) {
        if (auto* lineEdit = qobject_cast<QLineEdit*>(object)) {
            return lineEdit->isReadOnly();
        }
        if (auto* textEdit = qobject_cast<QTextEdit*>(object)) {
            return textEdit->isReadOnly();
        }
        if (auto* plainTextEdit = qobject_cast<QPlainTextEdit*>(object)) {
            return plainTextEdit->isReadOnly();
        }
        return false;
    }

    static bool shouldBlockKeyEvent(const QKeyEvent* event) {
        if (!event) {
            return false;
        }

        if (event->matches(QKeySequence::Copy) ||
            event->matches(QKeySequence::SelectAll)) {
            return false;
        }

        if (event->matches(QKeySequence::Paste) ||
            event->matches(QKeySequence::Cut) ||
            event->matches(QKeySequence::Undo) ||
            event->matches(QKeySequence::Redo)) {
            return true;
        }

        switch (event->key()) {
            case Qt::Key_Left:
            case Qt::Key_Right:
            case Qt::Key_Up:
            case Qt::Key_Down:
            case Qt::Key_Home:
            case Qt::Key_End:
            case Qt::Key_PageUp:
            case Qt::Key_PageDown:
            case Qt::Key_Tab:
            case Qt::Key_Backtab:
            case Qt::Key_Escape:
                return false;
            case Qt::Key_Backspace:
            case Qt::Key_Delete:
            case Qt::Key_Enter:
            case Qt::Key_Return:
                return true;
            default:
                break;
        }

        return !event->text().isEmpty();
    }

    bool handleReadOnlyKeyPress(QObject* watched, const QKeyEvent* keyEvent) {
        if (!keyEvent) {
            return false;
        }

        const bool isCopyOrSelectAll =
                keyEvent->matches(QKeySequence::Copy) ||
                keyEvent->matches(QKeySequence::SelectAll);
        const bool hasStrongModifier =
                (keyEvent->modifiers() &
                 (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier));
        const bool isPlainTextTyping =
                !hasStrongModifier && !keyEvent->text().isEmpty() &&
                !isCopyOrSelectAll;

        if (isPlainTextTyping) {
            // Strong mode: clear focus to reduce IME candidate UI showing up.
            if (getStrongMode(watched)) {
                if (auto* widget = qobject_cast<QWidget*>(watched)) {
                    widget->clearFocus();
                }
            }
            hideInputMethodPanel();
            return true;
        }

        if (shouldBlockKeyEvent(keyEvent)) {
            hideInputMethodPanel();
            return true;
        }

        return false;
    }

    static void hideInputMethodPanel() {
        if (!qApp) {
            return;
        }
        auto* inputMethod = qApp->inputMethod();
        if (!inputMethod) {
            return;
        }
        inputMethod->hide();  // safe; previously reset() was crashy on macOS
        // Some platforms may re-show immediately; hide again in the next cycle.
        QMetaObject::invokeMethod(qApp,
                                  []() {
                                      if (qApp && qApp->inputMethod()) {
                                          qApp->inputMethod()->hide();
                                      }
                                  },
                                  Qt::QueuedConnection);
    }

    bool getStrongMode(QObject* object) const {
        return mStrongObjects.count(object) != 0;
    }

    void setStrongMode(QObject* object, bool strong) {
        if (strong) {
            mStrongObjects.insert(object);
        } else {
            mStrongObjects.erase(object);
        }
    }

    bool getBlockDropsMode(QObject* object) const {
        return mBlockDropsObjects.count(object) != 0;
    }

    void setBlockDropsMode(QObject* object, bool blockDrops) {
        if (blockDrops) {
            mBlockDropsObjects.insert(object);
        } else {
            mBlockDropsObjects.erase(object);
        }
    }

    std::unordered_set<QObject*> mObservedObjects;
    std::unordered_set<QObject*> mProtectedEditors;
    std::unordered_map<QObject*, EditorState> mEditorState;
    std::unordered_set<QObject*> mStrongObjects;
    std::unordered_set<QObject*> mBlockDropsObjects;
};

}  // namespace

void installReadOnlyInputGuard(QObject* root, ReadOnlyInputGuardOptions options) {
    ReadOnlyInputGuard::instance()->install(root, options);
}

void installReadOnlyTextEditGuard(QObject* root) {
    installReadOnlyInputGuard(root, ReadOnlyInputGuardOptions{});
}

void installReadOnlyTextEditGuard(QObject* root, bool strongImeSuppressionWhenReadOnly) {
    ReadOnlyInputGuardOptions opt;
    opt.strongImeSuppressionWhenReadOnly = strongImeSuppressionWhenReadOnly;
    installReadOnlyInputGuard(root, opt);
}
