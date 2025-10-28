/*
 * ProgressBarDialog for displaying progress, application installation,transfer

 * Copyright 2024 ByteDance Ltd. All rights reserved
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

#include "progressbar-dialog.h"

#include "aemu/base/ScopeGuard.h"

#include <QApplication>
#include <QBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>

static const int kDefaultShowTime = 2000;
static const int kMinWaitTime = 50;

ProgressBarDialog::ProgressBarDialog(QWidget* parent) : QDialog(parent) {
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);

    this->initForm();
    this->setQtStyle();

    mAutoClose = true;
    mAutoReset = true;
    mForceHide = false;
    mShownOnce = false;
    mSetValueCalled = false;
    mCancellationFlag = false;
    mShowTime = kDefaultShowTime;

    setRange(0, 100);

    // Notify the external signal to also inform the internal system
    connect(mCancelButton, SIGNAL(clicked()), this, SIGNAL(canceled()));
    connect(this, SIGNAL(canceled()), this, SLOT(cancel()));

    mForceTimer = new QTimer(this);
    QObject::connect(mForceTimer, SIGNAL(timeout()), this, SLOT(forceShow()));
    mStartTime.start();
    mForceTimer->start(mShowTime);
}

ProgressBarDialog::~ProgressBarDialog() {}

void ProgressBarDialog::initForm() {
    resize(350, 128);

    QWidget* mainWidget = new QWidget(this);
    mainWidget->setObjectName("ProgressBarDialog");
    mainWidget->setProperty("ProgressBarDialog", true);
    QVBoxLayout* mainlayout = new QVBoxLayout(mainWidget);
    mainlayout->setContentsMargins(24, 24, 24, 24);

    mTitleLabel = new QLabel(this);
    mTitleLabel->setObjectName("TitleLabel");
    mTitleLabel->setText(tr("Saving File..."));
    mTitleLabel->setAlignment(Qt::AlignCenter);

    mProgressBar = new QProgressBar(this);
    mProgressBar->setMinimumSize(QSize(0, 12));
    mProgressBar->setMaximumSize(QSize(16777215, 12));
    mProgressBar->setRange(0, 100);
    mProgressBar->setValue(0);

    mCancelButton = new QPushButton("Cancel", this);
    mCancelButton->setObjectName("CancelButton");
    mCancelButton->setFlat(true);
    mCancelButton->setMinimumSize(QSize(0, 28));
    mCancelButton->setMaximumSize(QSize(16777215, 28));

    QWidget* horiWidget = new QWidget(this);
    QHBoxLayout* horiLayout = new QHBoxLayout(horiWidget);
    horiLayout->setContentsMargins(24, 0, 24, 0);
    horiLayout->addWidget(mCancelButton);

    mainlayout->addWidget(mTitleLabel);
    mainlayout->addSpacing(8);
    mainlayout->addWidget(mProgressBar);
    mainlayout->addSpacing(16);
    mainlayout->addWidget(horiWidget);

    QVBoxLayout* thisLayout = new QVBoxLayout(this);
    thisLayout->setContentsMargins(0, 0, 0, 0);
    thisLayout->addWidget(mainWidget);
}

void ProgressBarDialog::setQtStyle() {
    QStringList qss;
    qss << QString("#ProgressBarDialog{background-color:#232426;}");
    qss << QString("#ProgressBarDialog{border-radius:24px;}");
    qss << QString("#TitleLabel{font-size:600;color:rgba(255,255,255,0.85);}");
    qss << QString("QPushButton{border-radius:8px;}");
    qss << QString("QPushButton{background-color:#353637;}");
    qss << QString("QPushButton:hover{background-color:#454647;}");
    qss << QString("QPushButton:pressed{background-color:#535455;}");
    qss << QString("QProgressBar{text-align:center;font-size:12px;}");
    qss << QString("QProgressBar{color:white;border-radius:6px;}");
    qss << QString("QProgressBar{background:#353637;}");
    qss << QString("QProgressBar::chunk{border-radius:6px;}");
    qss << QString("QProgressBar::chunk{background:#529dff;}");
    this->setStyleSheet(qss.join(""));
}

void ProgressBarDialog::setAutoReset(bool reset) {
    mAutoReset = reset;
}

bool ProgressBarDialog::autoReset() const {
    return mAutoReset;
}

void ProgressBarDialog::setAutoClose(bool close) {
    mAutoClose = close;
}

bool ProgressBarDialog::autoClose() const {
    return mAutoClose;
}

QString ProgressBarDialog::labelText() const {
    return mTitleLabel->text();
}

bool ProgressBarDialog::wasCanceled() const {
    return mCancellationFlag;
}

int ProgressBarDialog::value() const {
    return mProgressBar->value();
}

void ProgressBarDialog::setLabelText(const QString& text) {
    if (!text.isNull()) {
        mTitleLabel->setText(text);
    } else {
        mTitleLabel->setHidden(true);
    }
}

void ProgressBarDialog::setCancelButtonText(const QString& cancelButtonText) {
    if (!cancelButtonText.isNull()) {
        mCancelButton->setText(cancelButtonText);
    } else {
        mCancelButton->setHidden(true);
    }
}

void ProgressBarDialog::setRange(int minimum, int maximum) {
    mProgressBar->setRange(minimum, maximum);
}

int ProgressBarDialog::maximum() const {
    return mProgressBar->maximum();
}

void ProgressBarDialog::setMaximum(int maximum) {
    mProgressBar->setMaximum(maximum);
}

int ProgressBarDialog::minimum() const {
    return mProgressBar->minimum();
}

int ProgressBarDialog::minimumDuration() const {
    return mShowTime;
}

void ProgressBarDialog::setMinimum(int minimum) {
    mProgressBar->setMinimum(minimum);
}

void ProgressBarDialog::setMinimumDuration(int ms) {
    mShowTime = ms;
    if (mProgressBar->value() == mProgressBar->minimum()) {
        mForceTimer->stop();
        mForceTimer->start(ms);
    }
}

void ProgressBarDialog::setValue(int progress) {
    if (mSetValueCalled && progress == mProgressBar->value())
        return;
    mProgressBar->setValue(progress);

    android::base::ScopeGuard exitAction([&progress, this]() {
        if (progress == mProgressBar->maximum() && mAutoReset) {
            reset();
        }
    });

    if (mShownOnce) {
        if (isModal()) {
            QApplication::processEvents();
        }
        return;
    }
    if ((!mSetValueCalled && progress == 0) || progress == minimum()) {
        mStartTime.start();
        mForceTimer->start(mShowTime);
        mSetValueCalled = true;
        exitAction.Disable();
        return;
    }

    mSetValueCalled = true;
    android::base::ScopeGuard showOnExit([this] {
        if (mCancellationFlag) {
            hide();
            return;
        }
        show();
        mShownOnce = true;
    });
    int elapsed = mStartTime.elapsed();
    if (elapsed >= mShowTime) {
        return;
    }
    if (elapsed <= kMinWaitTime) {
        showOnExit.Disable();
        return;
    }

    int estimate;
    int totalSteps = maximum() - minimum();
    int myprogress = progress - minimum();
    if (myprogress == 0) {
        myprogress = 1;
    }
    if ((totalSteps - myprogress) >= INT_MAX / elapsed) {
        estimate = (totalSteps - myprogress) / myprogress * elapsed;
    } else {
        estimate = elapsed * (totalSteps - myprogress) / myprogress;
    }
    bool need_show = estimate >= mShowTime;
    if (!need_show) {
        showOnExit.Disable();
    }
}

void ProgressBarDialog::cancel() {
    mForceHide = true;
    reset();
    mForceHide = false;
    mCancellationFlag = true;
}

void ProgressBarDialog::reset() {
    if (mAutoClose || mForceHide) {
        hide();
    }

    mProgressBar->reset();
    mCancellationFlag = false;
    mShownOnce = false;
    mSetValueCalled = false;
    mForceTimer->stop();

    if (mReceiverToDisconnectOnClose) {
        disconnect(this, SIGNAL(canceled()), mReceiverToDisconnectOnClose,
                   mMemberToDisconnectOnClose);
        mReceiverToDisconnectOnClose = 0;
    }
    mMemberToDisconnectOnClose.clear();
}

void ProgressBarDialog::forceShow() {
    mForceTimer->stop();
    if (mShownOnce || mCancellationFlag) {
        return;
    }

    show();
    mShownOnce = true;
}

void ProgressBarDialog::closeEvent(QCloseEvent* event) {
    emit canceled();
    QDialog::closeEvent(event);
}

void ProgressBarDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    mForceTimer->stop();
}

void ProgressBarDialog::open(QObject* receiver, const char* member) {
    connect(this, SIGNAL(canceled()), receiver, member);
    mReceiverToDisconnectOnClose = receiver;
    mMemberToDisconnectOnClose = member;
    QDialog::open();
}
