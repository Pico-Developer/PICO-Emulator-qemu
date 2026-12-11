/*
 * PEToolTip used for tooltips in the PICO Emulator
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

#include "PEToolTip.h"

#include <QApplication>
#include <QBasicTimer>
#include <QLabel>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>

class PToolTipLabel : public QFrame {
    Q_OBJECT

public:
    PToolTipLabel(const QString& text,
                  const QPoint& pos,
                  QWidget* w,
                  int msecDisplayTime);

    ~PToolTipLabel();
    static PToolTipLabel* instance;

    void init();
    void reuseTip(const QString& text, int msecDisplayTime, const QPoint& pos);
    void hideTip();
    void hideTipImmediately();
    void setTipRect(QWidget* w, const QRect& r);
    void restartExpireTimer(int msecDisplayTime);
    bool tipChanged(const QPoint& pos, const QString& text, QObject* o);

public:
    QLabel* label;
    QWidget* widget;
    QRect rect;
    bool fadingOut;
    QBasicTimer hideTimer, expireTimer;

protected:
    QSize sizeHint() const override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void timerEvent(QTimerEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
};

PToolTipLabel* PToolTipLabel::instance = nullptr;
PToolTipLabel::PToolTipLabel(const QString& text,
                             const QPoint& pos,
                             QWidget* w,
                             int msecDisplayTime)
    : QFrame(w) {
    delete instance;
    instance = this;
    fadingOut = false;
    setWindowFlags(Qt::ToolTip | Qt::NoDropShadowWindowHint |
                   Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);

    init();
    qApp->installEventFilter(this);
    reuseTip(text, msecDisplayTime, pos);
}

PToolTipLabel::~PToolTipLabel() {
    instance = nullptr;
}

void PToolTipLabel::init() {
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    label = new QLabel(this);
    label->setFrameStyle(QFrame::NoFrame);
    label->setAlignment(Qt::AlignCenter);
    label->setMargin(1 + style()->pixelMetric(QStyle::PM_ToolTipLabelFrameWidth,
                                              nullptr, this));
    label->setMouseTracking(true);
    label->setAutoFillBackground(true);

    QPalette palette = label->palette();
    label->setForegroundRole(QPalette::ToolTipText);
    label->setBackgroundRole(QPalette::ToolTipBase);
    label->setPalette(palette);
    ensurePolished();

    layout->addWidget(label);
    setLayout(layout);
}

void PToolTipLabel::reuseTip(const QString& text,
                             int msecDisplayTime,
                             const QPoint& pos) {
    if (label != nullptr) {
        label->setText(text);
        label->adjustSize();
        move(pos);
        restartExpireTimer(msecDisplayTime);
    }
}

void PToolTipLabel::hideTip() {
    if (!hideTimer.isActive())
        hideTimer.start(30, this);
}

void PToolTipLabel::hideTipImmediately() {
    close();  // to trigger QEvent::Close which stops the animation
    deleteLater();
}

void PToolTipLabel::setTipRect(QWidget* w, const QRect& r) {
    if (Q_UNLIKELY(!r.isNull() && !w)) {
        qWarning(
                "PToolTipLabel::setTipRect: Cannot pass null widget if rect is "
                "set");
        return;
    }
    widget = w;
    rect = r;
}

void PToolTipLabel::restartExpireTimer(int msecDisplayTime) {
    int time = 10000 + 40 * qMax(0, label->text().length() - 100);
    if (msecDisplayTime > 0)
        time = msecDisplayTime;
    expireTimer.start(time, this);
    hideTimer.stop();
}

bool PToolTipLabel::tipChanged(const QPoint& pos,
                               const QString& text,
                               QObject* o) {
    if (PToolTipLabel::instance->label->text() != text)
        return true;

    if (o != widget)
        return true;

    if (!rect.isNull())
        return !rect.contains(pos);
    else
        return false;
}

QSize PToolTipLabel::sizeHint() const {
    return QSize(30, 16);
}

void PToolTipLabel::mouseMoveEvent(QMouseEvent* event) {
    if (!rect.isNull()) {
        QPoint pos = event->globalPosition().toPoint();
        if (widget)
            pos = widget->mapFromGlobal(pos);
        if (!rect.contains(pos))
            hideTip();
    }
    QFrame::mouseMoveEvent(event);
}

void PToolTipLabel::timerEvent(QTimerEvent* event) {
    if (event->timerId() == hideTimer.timerId() ||
        event->timerId() == expireTimer.timerId()) {
        hideTimer.stop();
        expireTimer.stop();
        hideTipImmediately();
    }
}

bool PToolTipLabel::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
#ifdef Q_OS_MACOS
        case QEvent::KeyPress:
        case QEvent::KeyRelease: {
            const int key = static_cast<QKeyEvent*>(event)->key();
            // Anything except key modifiers or caps-lock, etc.
            if (key < Qt::Key_Shift || key > Qt::Key_ScrollLock)
                hideTipImmediately();
            break;
        }
#endif
        case QEvent::Leave:
            hideTip();
            break;

#if defined(Q_OS_QNX) || \
        defined(Q_OS_WASM)  // On QNX the window activate and focus events are
        // delayed and will appear
        // after the window is shown.
        case QEvent::WindowActivate:
        case QEvent::FocusIn:
            return false;
        case QEvent::WindowDeactivate:
            if (watched != this)
                return false;
            hideTipImmediately();
            break;
        case QEvent::FocusOut:
            if (reinterpret_cast<QWindow*>(watched) != windowHandle())
                return false;
            hideTipImmediately();
            break;
#else
        case QEvent::WindowActivate:
        case QEvent::WindowDeactivate:
        case QEvent::FocusIn:
        case QEvent::FocusOut:
#endif
        case QEvent::Close:
            // For QTBUG-55523 (QQC) specifically: Hide tooltip when windows are
            // closed, unless the close event is for the this tooltip, in which
            // case we don't recursively hide/close again.
            if (reinterpret_cast<QWindow*>(watched) != windowHandle() &&
                watched != this)
                hideTipImmediately();
            break;
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::Wheel:
            hideTipImmediately();
            break;

        case QEvent::MouseMove:
            if (watched == widget && !rect.isNull() &&
                !rect.contains(
                        static_cast<QMouseEvent*>(event)->position().toPoint()))
                hideTip();
        default:
            break;
    }
    return false;
}

void PEToolTip::showText(const QPoint& pos,
                         const QString& text,
                         QWidget* w,
                         const QRect& rect,
                         int msecDisplayTime) {
    if (PToolTipLabel::instance && PToolTipLabel::instance->isVisible()) {
        if (text.isEmpty()) {
            PToolTipLabel::instance->hideTip();
            return;
        } else if (!PToolTipLabel::instance->fadingOut) {
            // If the tip has changed, reuse the one
            // that is showing (removes flickering)
            QPoint localPos = pos;
            if (w)
                localPos = w->mapFromGlobal(pos);
            if (PToolTipLabel::instance->tipChanged(localPos, text, w)) {
                PToolTipLabel::instance->reuseTip(text, msecDisplayTime, pos);
                PToolTipLabel::instance->setTipRect(w, rect);
            }
            return;
        }
    }

    if (!text.isEmpty()) {  // no tip can be reused, create new tip:
        new PToolTipLabel(text, pos, w, msecDisplayTime);
        PToolTipLabel::instance->reuseTip(text, msecDisplayTime, pos);
        PToolTipLabel::instance->setTipRect(w, rect);
        PToolTipLabel::instance->setObjectName("PEToolTip");
        PToolTipLabel::instance->showNormal();
    }
}

void PEToolTip::hideText() {
    showText(QPoint(), QString());
}

bool PEToolTip::isVisible() {
    return (PToolTipLabel::instance != nullptr &&
            PToolTipLabel::instance->isVisible());
}

QString PEToolTip::text() {
    if (PToolTipLabel::instance != nullptr) {
        return PToolTipLabel::instance->label->text();
    }
    return QString();
}

#include "PEToolTip.moc"
