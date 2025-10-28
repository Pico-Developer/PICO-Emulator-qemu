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

#include "qt-tooltip-delegate.h"
#include "android/skin/qt/dpi-aware-window.h"

#include <QApplication>
#include <QBoxLayout>
#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QStyleOption>

class QtCustomToolTip : public QWidget {
public:
    QtCustomToolTip(const QString& text, QWidget* parent = nullptr)
        : QWidget(parent) {
        setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_StyledBackground, true);
        setAttribute(Qt::WA_OpaquePaintEvent, true);
        setProperty("QToolTipWidget", true);

        QLabel* label = new QLabel(text);
        label->setAlignment(Qt::AlignCenter);

        QVBoxLayout* layout = new QVBoxLayout(this);
        layout->addWidget(label);
        layout->setContentsMargins(0, 0, 0, 0);

        setLayout(layout);
    }

    void showToolTip(const QPoint& pos) {
        move(pos);
        show();
    }

    void hideToolTip() { hide(); }

    void setToolTip(const QString& text) {
        auto labelControl = findChild<QLabel*>();
        labelControl->setText(text);
        labelControl->adjustSize();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QStyleOption opt;
        opt.initFrom(this);
        QPainter p(this);
        style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
    }
};

static constexpr char kPopupPos[] = "PopupPos";
QtToolTipDelegate::QtToolTipDelegate(QObject* parent) : QObject(parent) {
    mTooltipWidgets.clear();

    connect(qApp, &QApplication::applicationStateChanged,
            this, &QtToolTipDelegate::onApplicationStateChanged);
}

QtToolTipDelegate::~QtToolTipDelegate() {
    removeAll();
}

QtToolTipDelegate& QtToolTipDelegate::instance() {
    static QtToolTipDelegate obj;
    return obj;
}

bool QtToolTipDelegate::eventFilter(QObject* watched, QEvent* event) {
    QWidget* widget = qobject_cast<QWidget*>(watched);
    if (!widget || !mTooltipWidgets.contains(widget)) {
        return QObject::eventFilter(watched, event);
    }

    if (event->type() == QEvent::Enter) {
        showToolTip(widget);
    } else if (event->type() == QEvent::Leave) {
        hideToolTip(widget);
    }
    return QObject::eventFilter(watched, event);
}

void QtToolTipDelegate::updateTheme(const QString& qss) {
    mStyleInfo = qss;
}

void QtToolTipDelegate::setToolTip(QWidget* widget,
                                   const QString& text,
                                   PopupPos pp) {
    if (widget == nullptr)
        return;

    QtCustomToolTip* custToolTip = nullptr;
    if (!mTooltipWidgets.contains(widget)) {
        custToolTip = new QtCustomToolTip(text, widget);
        mTooltipWidgets[widget] = custToolTip;
        widget->installEventFilter(this);
    }

    custToolTip = mTooltipWidgets[widget];
    custToolTip->setToolTip(text);
    custToolTip->setProperty(kPopupPos, pp);
}

void QtToolTipDelegate::removeOne(QWidget* widget) {
    if (!mTooltipWidgets.contains(widget)) {
        return;
    }

    mTooltipWidgets.remove(widget);
    widget->removeEventFilter(this);
}

void QtToolTipDelegate::removeAll() {
    mTooltipWidgets.clear();
}

void QtToolTipDelegate::showToolTip(QWidget* widget) {
    if (!mTooltipWidgets.contains(widget)) {
        return;
    }

    QtCustomToolTip* custToolTip = mTooltipWidgets[widget];
    int iPopup = custToolTip->property(kPopupPos).toInt();
    PopupPos pp = static_cast<PopupPos>(iPopup);

    // Spacing Between controls and tips
    QVector2D scaleFactor = DpiAwareWindow::scaleFactor(custToolTip);
    qreal minScale = qMin(scaleFactor.x(), scaleFactor.y());
    const int horiGap = 8 * scaleFactor.x();
    const int vertGap = 4 * scaleFactor.y();
    QSize tipSize(custToolTip->size());
    QPoint topLeft(widget->mapToGlobal(QPoint(0, 0)));
    switch (pp) {
        case Right:
            topLeft.setX(topLeft.x() + widget->width() + horiGap);
            topLeft.setY(topLeft.y() + widget->height() / 2 -
                         tipSize.height() / 2);
            break;
        case Up:
            topLeft.setX(topLeft.x() + widget->width() / 2 -
                         tipSize.width() / 2);
            topLeft.setY(topLeft.y() - widget->height() - vertGap);
            break;
        case Left:
            topLeft.setX(topLeft.x() - widget->width() - horiGap);
            break;
        case Down:
            topLeft.setX(topLeft.x() + widget->width() / 2 -
                         tipSize.width() / 2);
            topLeft.setY(topLeft.y() + widget->height() + vertGap);
            break;
        case Any:
            topLeft = QCursor::pos();
            break;
    }

    custToolTip->showToolTip(topLeft);
    custToolTip->setStyleSheet(mStyleInfo);
}

void QtToolTipDelegate::hideToolTip(QWidget* widget) {
    if (!mTooltipWidgets.contains(widget)) {
        return;
    }

    QtCustomToolTip* custToolTip = mTooltipWidgets[widget];
    custToolTip->hideToolTip();
}

void QtToolTipDelegate::onApplicationStateChanged(Qt::ApplicationState state) {
#ifdef __APPLE__
    if (state == Qt::ApplicationActive || state == Qt::ApplicationSuspended) {
        return;
    }

    const auto& toolWidgets = mTooltipWidgets.keys();
    foreach (const auto& w, toolWidgets) {
        hideToolTip(w);
    }
#else
    Q_UNUSED(state);
#endif
}
