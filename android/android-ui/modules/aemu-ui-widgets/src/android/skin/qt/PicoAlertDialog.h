/*
 * Copyright (c) 2025 ByteDance Ltd.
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

class QPushButton;
class PicoAlertDialogPrivate;
class PicoAlertDialog : public QDialog {
    Q_OBJECT

public:
    enum McdButton { Cancel = 0x01, Ok = 0x02, NoButton = 0x04 };
    Q_ENUM(McdButton)
    Q_DECLARE_FLAGS(McdButtons, McdButton)
    Q_FLAG(McdButtons)

    explicit PicoAlertDialog(QWidget* parent);
    PicoAlertDialog(const QString& text,
                    McdButtons buttons = {Ok, Cancel},
                    McdButton defaultButton = Ok,
                    QWidget* parent = nullptr);
    ~PicoAlertDialog();

    static int popup(const QString& text,
                     McdButtons buttons = {Ok, Cancel},
                     McdButton defaultButton = Ok,
                     QWidget* parent = nullptr);

    void setLabelText(const QString& text);
    QString labelText() const;

    void setDefaultButton(McdButton button);
    void setMcdButtons(McdButtons buttons);

    QPushButton* button(McdButton which);
    McdButton mcdButton(QPushButton* button) const;

Q_SIGNALS:
    void buttonClicked(QPushButton* button);

protected:
    const QScopedPointer<PicoAlertDialogPrivate> d_ptr;
    void setDefaultQss();

private:
    Q_DISABLE_COPY(PicoAlertDialog)
    Q_DECLARE_PRIVATE(PicoAlertDialog)
};
