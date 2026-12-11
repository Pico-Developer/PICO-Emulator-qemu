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

#include <QKeyEvent>
#include <QLineEdit>
#include <QProxyStyle>

class QInputMethodEvent;
class QVariant;

class LineEditProxyStyle : public QProxyStyle {
public:
    explicit LineEditProxyStyle(QStyle* style = nullptr) : QProxyStyle(style) {}

    int pixelMetric(PixelMetric metric,
                    const QStyleOption* option = 0,
                    const QWidget* widget = 0) const override {
        if (metric == QStyle::PM_TextCursorWidth)
            return 0;

        if (metric == QStyle::PM_SmallIconSize)
            return 16;

        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

class ControllerLineEdit : public QLineEdit {
    Q_OBJECT
public:
    explicit ControllerLineEdit(QWidget* parent = nullptr) : QLineEdit(parent) {
        setStyle(new LineEditProxyStyle(style()));
        setAttribute(Qt::WA_InputMethodEnabled, false);
        setContextMenuPolicy(Qt::NoContextMenu);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

signals:
    void editFocusIn();
};
