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

#include "PicoAlertDialog.h"

#include <QGraphicsDropShadowEffect>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

static constexpr auto kAlterDialogText = "AlertDialog";
static constexpr auto kTipLabelText = "Hello, Alert Message Dialog";
static constexpr auto kOkButtonText = "Ok";
static constexpr auto kCancelButtonText = "Cancel";

class PicoAlertDialogPrivate {
public:
    PicoAlertDialogPrivate(PicoAlertDialog* q) : q_ptr(q) {};
    QPushButton* button(PicoAlertDialog::McdButton which) const;
    PicoAlertDialog::McdButton button(QPushButton* button) const;

protected:
    void init(const QString& text = "");
    void setupLayout();
    void removeLayouts();
    void setClickedButton(QPushButton* button);
    int execReturnCode(QPushButton* button) const;

private:
    Q_DECLARE_PUBLIC(PicoAlertDialog)
    PicoAlertDialog* const q_ptr{nullptr};
    PicoAlertDialog::McdButtons _buttons;

    QWidget* _mainWidget{nullptr};
    QLabel* _label{nullptr};
    QPushButton* _cancelButton{nullptr};
    QPushButton* _okButton{nullptr};
    QPushButton* _defaultButton{nullptr};
    QPushButton* _clickedButton{nullptr};
};

QPushButton* PicoAlertDialogPrivate::button(
        PicoAlertDialog::McdButton which) const {
    if (!_buttons.testAnyFlag(which)) {
        return nullptr;
    }

    if (PicoAlertDialog::Cancel == which) {
        return _cancelButton;
    } else if (PicoAlertDialog::Ok == which) {
        return _okButton;
    }

    return nullptr;
}

PicoAlertDialog::McdButton PicoAlertDialogPrivate::button(
        QPushButton* button) const {
    if (_cancelButton == button) {
        return PicoAlertDialog::Cancel;
    } else if (_okButton == button) {
        return PicoAlertDialog::Ok;
    } else {
        return PicoAlertDialog::NoButton;
    }
}

void PicoAlertDialogPrivate::init(const QString& text) {
    Q_Q(PicoAlertDialog);

    _label = new QLabel(kTipLabelText);
    _label->setObjectName("alert_dialog_label");
    _label->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    _label->setOpenExternalLinks(true);

    _cancelButton = new QPushButton(kCancelButtonText);
    _cancelButton->setObjectName("cancel_button");
    _cancelButton->setMinimumHeight(32);
    _cancelButton->setFlat(true);

    _okButton = new QPushButton(kOkButtonText);
    _okButton->setObjectName("ok_button");
    _okButton->setMinimumHeight(32);
    _okButton->setFlat(true);

    _mainWidget = new QWidget;
    _mainWidget->setObjectName("main_widget");
    _mainWidget->setProperty("ColorGroup", "AlertDialog");

    QGraphicsDropShadowEffect* blureffect = new QGraphicsDropShadowEffect;
    blureffect->setOffset(0, 0);
    blureffect->setColor(QColor(0, 0, 0, 10));
    blureffect->setBlurRadius(30);
    _mainWidget->setGraphicsEffect(blureffect);

    QObject::connect(_cancelButton, &QPushButton::clicked, q,
                     [this] { setClickedButton(_cancelButton); });

    QObject::connect(_okButton, &QPushButton::clicked, q,
                     [this] { setClickedButton(_okButton); });

    setupLayout();
    if (!text.isEmpty()) {
        q->setLabelText(text);
    }

    q->setModal(true);
}

void PicoAlertDialogPrivate::setupLayout() {
    Q_Q(PicoAlertDialog);

    // Layout cleanup required
    removeLayouts();

    QVBoxLayout* parentLayout = new QVBoxLayout;
    parentLayout->setContentsMargins(0, 0, 0, 0);

    QVBoxLayout* mainLayout = new QVBoxLayout;
    mainLayout->setSpacing(0);
    mainLayout->setObjectName("mainLayout");
    mainLayout->setContentsMargins(24, 24, 24, 24);

    QHBoxLayout* topLayout = new QHBoxLayout;
    topLayout->setObjectName("topLayout");
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->addSpacing(10);
    topLayout->addWidget(_label);

    QHBoxLayout* bottomLayout = new QHBoxLayout;
    bottomLayout->setObjectName("bottomLayout");
    bottomLayout->setContentsMargins(0, 0, 0, 0);

    if (_buttons.testAnyFlag(PicoAlertDialog::NoButton)) {
        _buttons = PicoAlertDialog::Ok;
    }
    if (_buttons.testFlag(PicoAlertDialog::Cancel)) {
        bottomLayout->addWidget(_cancelButton);
        bottomLayout->addSpacing(10);
    }
    if (_buttons.testFlag(PicoAlertDialog::Ok)) {
        bottomLayout->addWidget(_okButton);
    }

    mainLayout->addLayout(topLayout);
    mainLayout->addSpacing(30);
    mainLayout->addLayout(bottomLayout);
    _mainWidget->setLayout(mainLayout);

    parentLayout->addWidget(_mainWidget);
    q->setLayout(parentLayout);
}

void PicoAlertDialogPrivate::removeLayouts() {
    Q_Q(PicoAlertDialog);

    if (_mainWidget && _mainWidget->layout()) {
        auto layout = _mainWidget->layout()->layout();
        auto count = layout->count();
        for (int i = count - 1; i >= 0; --i) {
            delete layout->takeAt(i);
        }
        delete _mainWidget->layout();
    }

    delete q->layout();
}

void PicoAlertDialogPrivate::setClickedButton(QPushButton* button) {
    Q_Q(PicoAlertDialog);

    _clickedButton = button;
    emit q->buttonClicked(_clickedButton);

    auto resultCode = execReturnCode(button);
    q->done(resultCode);
}

int PicoAlertDialogPrivate::execReturnCode(QPushButton* button) const {
    if (_cancelButton == button) {
        return QDialog::Rejected;
    } else if (_okButton == button) {
        return QDialog::Accepted;
    } else {
        return QDialog::Rejected;
    }
}

////////////////////PicoAlertDialog///////////////////////////////
PicoAlertDialog::PicoAlertDialog(QWidget* parent)
    : QDialog(parent), d_ptr(new PicoAlertDialogPrivate(this)) {
    setObjectName(kAlterDialogText);
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);

    resize(304, 135);

    Q_D(PicoAlertDialog);
    d->_buttons = Ok;
    d->init();

    setDefaultButton(Ok);
    setDefaultQss();
}

PicoAlertDialog::PicoAlertDialog(const QString& text,
                                 McdButtons buttons,
                                 McdButton defaultButton,
                                 QWidget* parent)
    : PicoAlertDialog(parent) {
    Q_D(PicoAlertDialog);

    if (!text.isEmpty()) {
        setLabelText(text);
    }

    d->_buttons = buttons;
    d->setupLayout();

    setDefaultButton(defaultButton);
    setDefaultQss();
}

PicoAlertDialog::~PicoAlertDialog() {}

int PicoAlertDialog::popup(const QString& text,
                           McdButtons buttons,
                           McdButton defaultButton,
                           QWidget* parent) {
    PicoAlertDialog box(text, buttons, defaultButton, parent);
    return box.exec();
}

void PicoAlertDialog::setLabelText(const QString& text) {
    Q_D(PicoAlertDialog);
    d->_label->setText(text);
    d->_label->setWordWrap(d->_label->textFormat() == Qt::RichText ||
                           (d->_label->textFormat() == Qt::AutoText &&
                            Qt::mightBeRichText(text)));
    d->setupLayout();
}

QString PicoAlertDialog::labelText() const {
    Q_D(const PicoAlertDialog);
    return d->_label->text();
}

void PicoAlertDialog::setDefaultButton(McdButton eButton) {
    Q_D(PicoAlertDialog);

    auto button = d->button(eButton);
    if (nullptr == button)
        return;

    if (d->_defaultButton) {
        d->_defaultButton->setProperty("DefaultButton", false);
        d->_defaultButton->style()->unpolish(d->_defaultButton);
        d->_defaultButton->style()->polish(d->_defaultButton);
    }

    d->_defaultButton = button;
    button->setDefault(true);
    button->setFocus();
    button->setProperty("DefaultButton", true);
    button->style()->unpolish(button);
    button->style()->polish(button);
    this->update();
}

void PicoAlertDialog::setMcdButtons(McdButtons buttons) {
    Q_D(PicoAlertDialog);
    d->_buttons = buttons;

    if (!buttons.testFlag(mcdButton(d->_defaultButton))) {
        d->_defaultButton = nullptr;
    }
    d->setupLayout();
}

QPushButton* PicoAlertDialog::button(McdButton which) {
    Q_D(const PicoAlertDialog);
    return d->button(which);
}

PicoAlertDialog::McdButton PicoAlertDialog::mcdButton(
        QPushButton* button) const {
    Q_D(const PicoAlertDialog);
    return (PicoAlertDialog::McdButton)d->execReturnCode(button);
}

void PicoAlertDialog::setDefaultQss() {
    QString wdgSelctor{"QWidget[ColorGroup=\"AlertDialog\"] "};
    QString btnSelctor = wdgSelctor + "QPushButton[DefaultButton=true]";

    QStringList qss;
    qss.append(wdgSelctor + "{border-radius: 24px;}");
    qss.append(wdgSelctor + "{background-color: #232426;}");
    qss.append(wdgSelctor +
               "{border:1px solid rgba(255, "
               "255, 255, 0.08);}");

    qss.append(wdgSelctor + "QLabel{font-size: 12px;}");
    qss.append(wdgSelctor + "QLabel{font-weight: 500;}");
    qss.append(wdgSelctor + "QLabel{background-color:#232426;}");
    qss.append(wdgSelctor + "QLabel{color:rgba(255, 255, 255, 0.95);}");

    qss.append(wdgSelctor + "QPushButton{border-radius: 8px;}");
    qss.append(wdgSelctor + "QPushButton{font-size: 12px;}");
    qss.append(wdgSelctor + "QPushButton{font-weight: 400;}");
    qss.append(wdgSelctor + "QPushButton{background-color:#353637;}");
    qss.append(wdgSelctor + "QPushButton{color:rgba(255, 255, 255, 0.7);}");

    qss.append(wdgSelctor + "QPushButton:hover{background-color:#454647;}");
    qss.append(wdgSelctor + "QPushButton:pressed{background-color:#535455;}");

    qss.append(btnSelctor + "{background-color:#564dff;}");
    qss.append(btnSelctor + ":hover{background-color:#645bff;}");
    qss.append(btnSelctor + ":pressed{background-color:#7169ff;}");

    setStyleSheet(qss.join(""));
}
