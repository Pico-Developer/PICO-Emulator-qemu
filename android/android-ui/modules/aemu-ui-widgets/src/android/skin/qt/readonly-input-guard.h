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

#pragma once

class QObject;

struct ReadOnlyInputGuardOptions {
    // Stronger IME suppression policy for read-only editors on macOS:
    // - On "typing" key presses, clear focus to prevent IME candidate UI from
    //   attaching to the widget.
    // - On focus-in, actively hide the IME panel.
    //
    // Default is false to preserve Qt's default UX (read-only editors can still
    // take focus for selection/copy).
    bool strongImeSuppressionWhenReadOnly = false;

    // If true, swallow Drop events on read-only editors to prevent text insertion.
    // Default true to harden against unintended modifications.
    bool blockDropsWhenReadOnly = true;
};

// Installs a shared event filter on supported text editor widgets under |root|.
// Existing descendants are guarded immediately, and dynamically added children
// are detected automatically.
//
// Supported widgets: QLineEdit, QTextEdit, QPlainTextEdit (and subclasses).
void installReadOnlyInputGuard(QObject* root,
                               ReadOnlyInputGuardOptions options = {});

// Backward compatible wrappers (older naming).
void installReadOnlyTextEditGuard(QObject* root);
void installReadOnlyTextEditGuard(QObject* root,
                                  bool strongImeSuppressionWhenReadOnly);
