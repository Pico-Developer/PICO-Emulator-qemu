/*
 * PEMessageBox for emulator prompt window design and interaction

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

#include <QCheckBox>
#include <QDialog>
#include <QFont>
#include <QHash>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QString>

class PEMessageBox : public QDialog {
    Q_OBJECT
public:
    enum Icon {
        NoIcon = 0,
        Information = 1,
        Warning = 2,
        Critical = 3,
        Question = 4
    };
    Q_ENUM(Icon)

    enum AlertButton {
        NoButton = 0x00000000,
        Cancel = 0x00000001,
        Ok = 0x00000002,
        No = 0x00000004,
        Yes = 0x00000008,

        Escape = 0x0000010,    // internal
        FirstButton = Cancel,  // internal
        LastButton = Yes,      // internal
    };

    Q_DECLARE_FLAGS(AlertButtons, AlertButton)
    Q_FLAG(AlertButtons)

    explicit PEMessageBox(QWidget* parent = nullptr);
    PEMessageBox(Icon icon,
                 const QString& title,
                 const QString& text,
                 AlertButtons buttons = NoButton,
                 QWidget* parent = nullptr);
    virtual ~PEMessageBox();

    void setAllButtons(AlertButtons buttons);
    AlertButtons alertButtons() const;
    AlertButton alertButton(QAbstractButton* button) const;
    QAbstractButton* button(AlertButton which) const;

    QPushButton* defaultButton() const;
    void setDefaultButton(QPushButton* button);
    void setDefaultButton(AlertButton button);

    QAbstractButton* clickedButton() const;

    using QDialog::open;
    void open(QObject* receiver, const char* member);

    QString title() const;
    void setTitle(const QString& title);

    QString text() const;
    void setText(const QString& text);

    Icon icon() const;
    void setIcon(Icon);

    QPixmap iconPixmap() const;
    void setIconPixmap(const QPixmap& pixmap);

    void setCheckBox(QCheckBox* cb);
    QCheckBox* checkBox() const;

    static QString generateAlphaString(int length);

    static AlertButton information(QWidget* parent,
                                   const QString& title,
                                   const QString& text,
                                   AlertButtons buttons = Ok,
                                   AlertButton defaultButton = Ok);

    static AlertButton question(QWidget* parent,
                                const QString& title,
                                const QString& text,
                                AlertButtons buttons = AlertButtons(Yes | No),
                                AlertButton defaultButton = Yes);
    static AlertButton warning(QWidget* parent,
                               const QString& title,
                               const QString& text,
                               AlertButtons buttons = Ok,
                               AlertButton defaultButton = Ok);
    static AlertButton critical(QWidget* parent,
                                const QString& title,
                                const QString& text,
                                AlertButtons buttons = Ok,
                                AlertButton defaultButton = Ok);

Q_SIGNALS:
    void buttonClicked(QAbstractButton* button);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private slots:
    void clicked();

private:
    void init(const QString& title = QString(),
              const QString& text = QString());
    void setStyleQss();
    void setupLayout();
    QPushButton* createButton(const QString& text, AlertButton rbtn);

    QString elidedText(const QFont& font,
                       const QString& text,
                       int maxWidth,
                       int maxLines = 2);
    void updateControlsWidth();

private:
    QWidget* mMainWidget = nullptr;
    QLabel* mIconLabel = nullptr;
    QLabel* mTitleLabel = nullptr;
    QLabel* mMsgLabel = nullptr;
    QCheckBox* mCheckBox = nullptr;
    QPushButton* mDefaultButton = nullptr;
    QPushButton* mClickedButton = nullptr;
    PEMessageBox::Icon mIcon = PEMessageBox::NoIcon;

    QList<QAbstractButton*> mButtonList;
    QHash<QPushButton*, AlertButton> mButtonHash;

    bool mDetectedEscapeKey = false;
};
