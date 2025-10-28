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

#include "pemessagebox.h"

#include <QFontMetrics>
#include <QIcon>
#include <QMetaEnum>
#include <QStyle>
#include <QTextLayout>

static constexpr int kLabelMargin = 12;
static constexpr int kWidgetMinWidth = 324;
static constexpr int kWidgetMaxWidth = 648;
static constexpr char kLabelTextProp[] = "LabelText";
static constexpr char kMessageBoxName[] = "PEMessageBox";

PEMessageBox::PEMessageBox(QWidget* parent) : QDialog(parent) {
    init();
    setupLayout();
    setStyleQss();
}

PEMessageBox::PEMessageBox(PEMessageBox::Icon icon,
                           const QString& title,
                           const QString& text,
                           AlertButtons buttons,
                           QWidget* parent)
    : QDialog(parent) {
    init(title, text);
    setIcon(icon);
    if (buttons != NoButton) {
        setAllButtons(buttons);
    }

    setStyleQss();
    setupLayout();
}

PEMessageBox::~PEMessageBox() {}

void PEMessageBox::init(const QString& title, const QString& text) {
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_StyledBackground, true);
    setProperty("canMove", true);
    installEventFilter(this);

    QVBoxLayout* thisLayout = new QVBoxLayout(this);
    thisLayout->setContentsMargins(0, 0, 0, 0);
    mMainWidget = new QWidget(this);
    mMainWidget->setObjectName(kMessageBoxName);
    mMainWidget->setProperty(kMessageBoxName, true);
    thisLayout->addWidget(mMainWidget);

    mIconLabel = new QLabel;
    mIconLabel->setObjectName(QLatin1String("IconLabel"));
    mIconLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    mIconLabel->setMinimumSize(QSize(32, 32));
    mIconLabel->setMaximumSize(QSize(32, 32));
    mIconLabel->setAlignment(Qt::AlignCenter);

    mTitleLabel = new QLabel(title);
    mTitleLabel->setObjectName(QLatin1String("TitleLabel"));
    mTitleLabel->setProperty(kLabelTextProp, title);
    mTitleLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    mTitleLabel->setMinimumSize(QSize(0, 16));
    mTitleLabel->setMaximumSize(QSize(16777215, 16));
    mTitleLabel->setAlignment(Qt::AlignCenter);

    mMsgLabel = new QLabel(text);
    mMsgLabel->setObjectName(QLatin1String("MsgLabel"));
    mMsgLabel->setProperty(kLabelTextProp, text);
    mMsgLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    mMsgLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    mMsgLabel->setMinimumSize(QSize(0, 30));
    mMsgLabel->setMaximumSize(QSize(16777215, 30));
    mMsgLabel->setWordWrap(true);

    setModal(true);
}

void PEMessageBox::setupLayout() {
    delete mMainWidget->layout();

    QVBoxLayout* mainLayout = new QVBoxLayout(mMainWidget);
    mainLayout->setContentsMargins(24, 24, 24, 24);
    mainLayout->setObjectName(QLatin1String("pemsgbox_mainLayout"));

    // The composition of basic widgets is as follows
    // top(24)+title(16)+title-msg(8)+msg(30)+button(32)+bottom(24)
    int updateHeight = 134;

    bool hasIcon = !mIconLabel->pixmap().isNull(); 
    if (hasIcon) {
        QHBoxLayout* iconLayout = new QHBoxLayout();
        iconLayout->setContentsMargins(0, 0, 0, 0);
        auto hspi1 = new QSpacerItem(10, 10, QSizePolicy::Expanding,
                                     QSizePolicy::Minimum);
        auto hspi2 = new QSpacerItem(10, 10, QSizePolicy::Expanding,
                                     QSizePolicy::Minimum);
        iconLayout->addItem(hspi1);
        iconLayout->addWidget(mIconLabel);
        iconLayout->addItem(hspi2);

        auto vspi1 = new QSpacerItem(10, 6, QSizePolicy::Minimum,
                                     QSizePolicy::Fixed);
        auto vspi2 = new QSpacerItem(10, 16, QSizePolicy::Minimum,
                                     QSizePolicy::Fixed);
        mainLayout->addItem(vspi1);
        mainLayout->addLayout(iconLayout);
        mainLayout->addItem(vspi2);

        updateHeight += mIconLabel->height() + 6 + 16;
    }

    mainLayout->addWidget(mTitleLabel);
    mainLayout->addItem(
            new QSpacerItem(10, 8, QSizePolicy::Minimum, QSizePolicy::Fixed));
    mainLayout->addWidget(mMsgLabel);

    if (mCheckBox) {
        updateHeight += mCheckBox->height() + 10 + 10;
        mainLayout->addItem(new QSpacerItem(12, 10, QSizePolicy::Minimum,
                                            QSizePolicy::Fixed));
        mainLayout->addWidget(mCheckBox);
        mainLayout->addItem(new QSpacerItem(12, 10, QSizePolicy::Minimum,
                                            QSizePolicy::Fixed));
    } else {
        mainLayout->addItem(new QSpacerItem(12, 16, QSizePolicy::Minimum,
                                            QSizePolicy::Fixed));
    }

    int buttonCount = mButtonList.count();
    if (buttonCount > 0) {
        QHBoxLayout* buttonLayout = new QHBoxLayout();
        buttonLayout->setContentsMargins(0, 0, 0, 0);
        for (int i = 0; i < buttonCount; ++i) {
            if (i != 0) {
                buttonLayout->addItem(new QSpacerItem(6, 10, QSizePolicy::Fixed,
                                                      QSizePolicy::Minimum));
            }
            buttonLayout->addWidget(mButtonList.at(i));
        }
        mainLayout->addLayout(buttonLayout);
    }

    setFixedSize(size().width(), updateHeight);

    // Re-render component styles to ensure the interface reflects the latest
    // updates. This prevents MsgLabel from failing to retrieve the updated font
    // size from the stylesheet
    ensurePolished();
    updateControlsWidth();
}

QPushButton* PEMessageBox::createButton(const QString& text,
                                        PEMessageBox::AlertButton rbtn) {
    QPushButton* button = new QPushButton(text);
    button->setObjectName(QLatin1String("ClickButton"));
    QSizePolicy szp(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    szp.setHorizontalStretch(0);
    szp.setVerticalStretch(0);
    szp.setHeightForWidth(button->sizePolicy().hasHeightForWidth());
    button->setSizePolicy(szp);
    button->setMinimumSize(QSize(0, 32));
    button->setMaximumSize(QSize(16777215, 32));

    connect(button, &QPushButton::clicked, this, &PEMessageBox::clicked);
    mButtonHash.insert(button, rbtn);
    return button;
}

void PEMessageBox::setAllButtons(AlertButtons buttons) {
    QMetaObject metaObj = PEMessageBox::staticMetaObject;
    int index = metaObj.indexOfEnumerator("AlertButton");
    Q_ASSERT(index >= 0);
    QMetaEnum metaEnum = metaObj.enumerator(index);

    uint mask = PEMessageBox::FirstButton;
    while (mask <= PEMessageBox::LastButton) {
        uint sb = buttons & mask;
        mask <<= 1;
        if (!sb) {
            continue;
        }

        QString text = metaEnum.valueToKey((PEMessageBox::AlertButton)sb);
        mButtonList.append(createButton(text, (PEMessageBox::AlertButton)sb));
    }
}

PEMessageBox::AlertButtons PEMessageBox::alertButtons() const {
    AlertButtons totalButtons = NoButton;
    QHash<QPushButton*, AlertButton>::const_iterator it =
            mButtonHash.constBegin();
    while (it != mButtonHash.constEnd()) {
        totalButtons |= it.value();
        ++it;
    }
    return totalButtons;
}

PEMessageBox::AlertButton PEMessageBox::alertButton(
        QAbstractButton* button) const {
    return mButtonHash.value(static_cast<QPushButton*>(button));
}

QAbstractButton* PEMessageBox::button(AlertButton which) const {
    return mButtonHash.key(which);
}

void PEMessageBox::setStyleQss() {
    QString styleStr = R"(
        #PEMessageBox {
            background-color: #232426;
            border-radius: 24px;
            border: 1px solid rgba(255, 255, 255, 0.1);
        }

        #TitleLabel {
            font-size: 14px;
            font-weight: 600;
            color: rgba(255, 255, 255, 0.95);
            background-color: transparent;
        }

        #MsgLabel {
            font-size: 11px;
            font-weight: 400;
            color: rgba(255, 255, 255, 0.75);
            background-color: transparent;
        }

        #ClickButton {
            border-radius: 8px;
            font-size: 12px;
            font-weight: 500;
            color: rgba(255, 255, 255, 0.7);
            background-color: #353637;
        }
        #ClickButton:hover {
            background-color: #454647;
        }
        #ClickButton:pressed {
            background-color: #535455;
        }
        #ClickButton:focus {
            outline: none;
        }

        #CheckButton {
            font-size: 11px;
            font-weight: 400;
            color: rgba(255, 255, 255, 0.75);
            background-color: transparent;
        }
        #CheckButton::indicator {
            width: 20px;
            height: 20px;
        }
        #CheckButton::indicator:checked {
            image: url(:/pico-dark/msgbox_checked);
        }
        #CheckButton::indicator:unchecked {
            image: url(:/pico-dark/msgbox_unchecked);
        }

        #DefaultButton {
            border-radius: 8px;
            font-size: 12px;
            font-weight: 500;
            color: rgba(255, 255, 255, 0.7);
            background-color: #564dff;
        }
        #DefaultButton:hover {
            background-color: #645bff;
        }
        #DefaultButton:pressed {
            background-color: #7169ff;
        }
        #DefaultButton:focus {
            outline: none;
        }
    )";

    setStyleSheet(styleStr);
}

static QString platformLineSeparator() {
#ifdef Q_OS_WIN
    return "\r\n";  // Windows
#else
    return "\n";  // Linux/MacOS
#endif
}

QString PEMessageBox::elidedText(const QFont& font,
                                 const QString& text,
                                 int maxWidth,
                                 int maxLines) {
    QFontMetrics fontMetrics(font);
    QStringList elidedLines;

    QString remainingText = text;
    while (!remainingText.isEmpty() && elidedLines.size() < maxLines) {
        QString elidedText =
                fontMetrics.elidedText(remainingText, Qt::ElideRight, maxWidth);
        // After calculating new row data with elidedText,
        // if there is no remaining data, it's the last row.
        if (elidedText.length() >= remainingText.length()) {
            elidedLines.append(elidedText);
            break;
        }

        // Keep all data for last row; otherwise, remove last character
        if (elidedLines.size() == maxLines - 1) {
            elidedLines.append(elidedText);
            break;
        }

        // Remove the ellipsis at the end, only one character
        elidedText.chop(1);

        // Concatenate next the character of remaining data
        int length = elidedText.length();
        elidedText += remainingText.mid(length, 1);
        elidedLines.append(elidedText);

        remainingText = remainingText.mid(length + 1);
    }

    return elidedLines.join(platformLineSeparator());
}

void PEMessageBox::updateControlsWidth() {
    QMargins margins = mMainWidget->layout()->contentsMargins();
    int spacing = margins.left() + margins.right();
    int labelMinWidth = kWidgetMinWidth - spacing;
    int labelMaxWidth = kWidgetMaxWidth - spacing;

    QString msgText = mMsgLabel->property(kLabelTextProp).toString();
    QFontMetrics metrics(mMsgLabel->font(), mMsgLabel);
    int msgWidth = metrics.horizontalAdvance(msgText);
    if (msgWidth >= labelMaxWidth * 2) {
        mMsgLabel->setFixedWidth(labelMaxWidth);
    } else if (msgWidth < labelMinWidth * 2) {
        mMsgLabel->setFixedWidth(labelMinWidth + kLabelMargin);
    } else {
        mMsgLabel->setFixedWidth((msgWidth) / 2 + kLabelMargin);
    }

    const QFont& font = mMsgLabel->font();
    QString newText = elidedText(font, msgText, mMsgLabel->width());
    mMsgLabel->setText(newText);

    setFixedWidth(mMsgLabel->width() + spacing - kLabelMargin);
}

QPushButton* PEMessageBox::defaultButton() const {
    return mDefaultButton;
}

void PEMessageBox::setDefaultButton(QPushButton* button) {
    if (!mButtonList.contains(button)) {
        return;
    }

    mDefaultButton = button;
    button->setObjectName("DefaultButton");
    button->setDefault(true);
    button->setFocus();

    // Use polish or setStyleSheet to force style update
    style()->polish(button);
}

void PEMessageBox::setDefaultButton(PEMessageBox::AlertButton button) {
    QPushButton* pushButton = mButtonHash.key(button);
    if (pushButton != nullptr) {
        setDefaultButton(pushButton);
    }
}

QAbstractButton* PEMessageBox::clickedButton() const {
    return mClickedButton;
}

void PEMessageBox::open(QObject* receiver, const char* member) {
    const char* signal = member && strchr(member, '*')
                                 ? SIGNAL(buttonClicked(QAbstractButton*))
                                 : SIGNAL(finished(int));
    connect(this, signal, receiver, member);
    QDialog::open();
}

QString PEMessageBox::title() const {
    return mTitleLabel->text();
}

void PEMessageBox::setTitle(const QString& title) {
    mTitleLabel->setText(title);
    setupLayout();
}

QString PEMessageBox::text() const {
    return mMsgLabel->text();
}

void PEMessageBox::setText(const QString& text) {
    mMsgLabel->setText(text);
    mMsgLabel->setProperty(kLabelTextProp, text);
    setupLayout();
}

PEMessageBox::Icon PEMessageBox::icon() const {
    return mIcon;
}

void PEMessageBox::setIcon(Icon icon) {
    QIcon tmpIcon;
    switch (icon) {
        case PEMessageBox::Information:
            tmpIcon = QIcon(":/pico-dark/msgbox_info");
            break;
        case PEMessageBox::Warning:
            tmpIcon = QIcon(":/pico-dark/msgbox_warn");
            break;
        case PEMessageBox::Critical:
            tmpIcon = QIcon(":/pico-dark/msgbox_error");
            break;
        case PEMessageBox::Question:
            tmpIcon = QIcon(":/pico-dark/msgbox_question");
        default:
            break;
    }

    setIconPixmap(tmpIcon.pixmap(32, 32));
    mIcon = icon;
}

QPixmap PEMessageBox::iconPixmap() const {
    if (mIconLabel && !mIconLabel->pixmap().isNull()) {
        return mIconLabel->pixmap();
    }
    return QPixmap();
}

void PEMessageBox::setIconPixmap(const QPixmap& pixmap) {
    mIconLabel->setPixmap(pixmap);
    mIcon = NoIcon;
    setupLayout();
}

void PEMessageBox::setCheckBox(QCheckBox* cb) {
    if (cb == mCheckBox) {
        return;
    }

    cb->setObjectName(QLatin1String("CheckButton"));
    cb->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    cb->setMinimumSize(QSize(0, 20));
    cb->setMaximumSize(QSize(16777215, 20));

    if (mCheckBox) {
        mCheckBox->hide();
        mMainWidget->layout()->removeWidget(mCheckBox);
        if (mCheckBox->parentWidget() == this) {
            mCheckBox->setParent(0);
            mCheckBox->deleteLater();
        }
    }

    mCheckBox = cb;
    setupLayout();
}

QCheckBox* PEMessageBox::checkBox() const {
    return mCheckBox;
}

bool PEMessageBox::eventFilter(QObject* watched, QEvent* event) {
    QWidget* w = qobject_cast<QWidget*>(watched);
    if (w && !w->property("canMove").toBool()) {
        return QObject::eventFilter(watched, event);
    }

    static QPoint mousePoint;
    static bool mousePressed = false;
    QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
    if (mouseEvent->type() == QEvent::MouseButtonPress) {
        if (mouseEvent->button() == Qt::LeftButton) {
            mousePressed = true;
            mousePoint = mouseEvent->globalPos() - pos();
        }
    } else if (mouseEvent->type() == QEvent::MouseButtonRelease) {
        mousePressed = false;
    } else if (mouseEvent->type() == QEvent::MouseMove) {
        if (mousePressed) {
            this->move(mouseEvent->globalPos() - mousePoint);
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}

void PEMessageBox::closeEvent(QCloseEvent* e) {
    if (!mDetectedEscapeKey) {
        e->ignore();
        return;
    }

    setResult(Escape);
    emit finished(Escape);
    emit rejected();
}

void PEMessageBox::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        mDetectedEscapeKey = true;
        close();
        return;
    }

    mDetectedEscapeKey = false;
    QDialog::keyPressEvent(event);
}

void PEMessageBox::clicked() {
    QPushButton* sndObj = qobject_cast<QPushButton*>(sender());
    Q_ASSERT(sndObj != nullptr);
    mClickedButton = sndObj;

    const auto itrFind = mButtonHash.constFind(sndObj);
    if (itrFind == mButtonHash.constEnd()) {
        return;
    }

    AlertButton enumBtn = itrFind.value();
    switch (enumBtn) {
        case PEMessageBox::Yes:
        case PEMessageBox::Ok:
            emit accepted();
            break;
        case PEMessageBox::No:
        case PEMessageBox::Cancel:
            emit rejected();
        default:
            break;
    }

    emit buttonClicked(sndObj);
    QDialog::done(enumBtn);
}

QString PEMessageBox::generateAlphaString(int length) {
    QString result;
    result.reserve(length);

    const QString alphabet = "abcdefghijklmnopqrstuvwxyz";
    const int alphabetSize = alphabet.length();

    int fullCycles = length / alphabetSize;
    int remainingLetters = length % alphabetSize;

    result += alphabet.repeated(fullCycles);
    if (remainingLetters > 0) {
        result.append(alphabet.left(remainingLetters));
    }

    return result;
}

static PEMessageBox::AlertButton showMessageBox(
        QWidget* parent,
        PEMessageBox::Icon icon,
        const QString& title,
        const QString& text,
        PEMessageBox::AlertButtons buttons,
        PEMessageBox::AlertButton defaultButton) {
    PEMessageBox msgBox(icon, title, text, buttons, parent);

    auto button = qobject_cast<QPushButton*>(msgBox.button(defaultButton));
    if (button) {
        msgBox.setDefaultButton(button);
    }

    return static_cast<PEMessageBox::AlertButton>(msgBox.exec());
}

PEMessageBox::AlertButton PEMessageBox::information(QWidget* parent,
                                                    const QString& title,
                                                    const QString& text,
                                                    AlertButtons buttons,
                                                    AlertButton defaultButton) {
    return showMessageBox(parent, Information, title, text, buttons,
                          defaultButton);
}

PEMessageBox::AlertButton PEMessageBox::question(QWidget* parent,
                                                 const QString& title,
                                                 const QString& text,
                                                 AlertButtons buttons,
                                                 AlertButton defaultButton) {
    return showMessageBox(parent, Question, title, text, buttons,
                          defaultButton);
}

PEMessageBox::AlertButton PEMessageBox::warning(QWidget* parent,
                                                const QString& title,
                                                const QString& text,
                                                AlertButtons buttons,
                                                AlertButton defaultButton) {
    return showMessageBox(parent, Warning, title, text, buttons, defaultButton);
}

PEMessageBox::AlertButton PEMessageBox::critical(QWidget* parent,
                                                 const QString& title,
                                                 const QString& text,
                                                 AlertButtons buttons,
                                                 AlertButton defaultButton) {
    return showMessageBox(parent, Critical, title, text, buttons,
                          defaultButton);
}
