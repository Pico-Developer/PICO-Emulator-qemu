/*
 * QtToolTipDelegate for emulator theme style settings
 * Copyright (c) 2024 ByteDance Ltd. All rights reserved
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
#include <QWidget>
#include <QMap>

class QtCustomToolTip;
class QtToolTipDelegate : public QObject
{
    Q_OBJECT
public:
    enum PopupPos {
        Left,
        Right,
        Up,
        Down,
        Any
    };
    Q_ENUM(PopupPos)

    static QtToolTipDelegate& instance();

    void updateTheme(const QString& qss);
    void setToolTip(QWidget *widget, const QString& text, PopupPos pp = Any);
    void removeOne(QWidget *widget);
    void removeAll();

private:
    explicit QtToolTipDelegate(QObject *parent = nullptr);
    ~QtToolTipDelegate();

    QtToolTipDelegate(const QtToolTipDelegate&) = delete;
    QtToolTipDelegate& operator=(const QtToolTipDelegate) = delete;

private slots:
    void onApplicationStateChanged(Qt::ApplicationState state);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showToolTip(QWidget *widget);
    void hideToolTip(QWidget *widget);

private:
    QString mStyleInfo;
    QMap<QWidget*, QtCustomToolTip*> mTooltipWidgets;
};

