/*
 * ProgressBarDialog for displaying progress, application installation, transfer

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

#pragma once
#include <QDialog>
#include <QElapsedTimer>
#include <QPointer>

class QLabel;
class QPushButton;
class QProgressBar;
class QTimer;

class ProgressBarDialog : public QDialog {
    Q_OBJECT
    Q_DISABLE_COPY(ProgressBarDialog)

public:
    explicit ProgressBarDialog(QWidget* parent = nullptr);
    ~ProgressBarDialog();

    void setAutoReset(bool reset);
    bool autoReset() const;
    void setAutoClose(bool close);
    bool autoClose() const;

    QString labelText() const;
    bool wasCanceled() const;

    int value() const;

    int maximum() const;
    int minimum() const;

    int minimumDuration() const;

    using QDialog::open;
    void open(QObject* receiver, const char* member);

public Q_SLOTS:
    void setLabelText(const QString& text);
    void setCancelButtonText(const QString& cancelButtonText);
    void setRange(int minimum, int maximum);
    void setMaximum(int maximum);
    void setMinimum(int minimum);
    void setMinimumDuration(int ms);
    void setValue(int progress);
    void cancel();
    void reset();

Q_SIGNALS:
    void canceled();

protected Q_SLOTS:
    void forceShow();

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void initForm();
    void setQtStyle();

private:
    QLabel* mTitleLabel;
    QPushButton* mCloseButton;
    QProgressBar* mProgressBar;
    QPushButton* mCancelButton;

    bool mAutoClose;
    bool mAutoReset;
    bool mForceHide;
    bool mShownOnce;
    bool mSetValueCalled;
    bool mCancellationFlag;

    int mShowTime;
    QTimer* mForceTimer;
    QElapsedTimer mStartTime;

    QPointer<QObject> mReceiverToDisconnectOnClose;
    QByteArray mMemberToDisconnectOnClose;
};
