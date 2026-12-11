/*
 * A simple progress dialog use Qt
 *
 * Copyright (c) 2024 ByteDance Ltd.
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

#include "pico-progress-dialog.h"
#include <QMouseEvent>
#include <QPoint>
#include "ui_pico-progress-dialog.h"

static QPoint sDragStartPoint;
static bool sLeftKeyIsPressed;

PicoProgressDialog::PicoProgressDialog(QWidget* parent, InitFunc initFunc)
    : QDialog(parent), ui(new Ui::PicoProgressDialog) {
    ui->setupUi(this);
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    connect(ui->btnClose, &QPushButton::clicked, this, &QWidget::close);

    initFunc(this);
}

PicoProgressDialog::~PicoProgressDialog()
{
    disconnect();
    close();
    delete ui;
}

int PicoProgressDialog::minimum() const
{
    return ui->progressBar->minimum();
}

int PicoProgressDialog::maximum() const
{
    return ui->progressBar->maximum();
}

int PicoProgressDialog::value() const
{
    return ui->progressBar->value();
}

QString PicoProgressDialog::labelText() const
{
    return ui->labelTipInfo->text();
}

void PicoProgressDialog::setMaximum(int maximum)
{
    ui->progressBar->setMaximum(maximum);
}

void PicoProgressDialog::setMinimum(int minimum)
{
    ui->progressBar->setMinimum(minimum);
}

void PicoProgressDialog::setRange(int minimum, int maximum)
{
    ui->progressBar->setRange(minimum, maximum);
}

void PicoProgressDialog::setValue(int progress)
{
    if (progress == ui->progressBar->value())
        return;

    ui->progressBar->setValue(progress);
}

void PicoProgressDialog::setLabelTitle(const QString &title)
{
    ui->labelTitle->setText(title);
}

void PicoProgressDialog::setLabelText(const QString &text)
{
    int labelWidth = ui->labelTipInfo->width();
    QString newText = ui->labelTipInfo->fontMetrics().elidedText(text,Qt::ElideRight,labelWidth);
    ui->labelTipInfo->setText(newText);
}

void PicoProgressDialog::closeEvent(QCloseEvent *e)
{
    emit canceled();
    QDialog::closeEvent(e);
}

void PicoProgressDialog::mousePressEvent(QMouseEvent* event) {
#if QT_VERSION >= 0x060000
    QPoint curMousePos = event->globalPosition().toPoint();
#else
    QPoint curMousePos = event->globalPos();
#endif

    if (event->button() == Qt::LeftButton &&
        ui->widgetTitle->geometry().contains(curMousePos -
                                             this->frameGeometry().topLeft())) {
        sDragStartPoint = curMousePos;
        sLeftKeyIsPressed = true;
    }
    event->ignore();
}

void PicoProgressDialog::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        sLeftKeyIsPressed = false;
    }
    event->ignore();
}

void PicoProgressDialog::mouseMoveEvent(QMouseEvent* event) {
    if (sLeftKeyIsPressed) {
#if QT_VERSION >= 0x060000
        QPoint curMousePos = event->globalPosition().toPoint();
#else
        QPoint curMousePos = event->globalPos();
#endif
        this->move(this->pos() + curMousePos - sDragStartPoint);
        sDragStartPoint = curMousePos;
    }
    event->ignore();
}
