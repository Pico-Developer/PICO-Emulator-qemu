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

#include <QApplication>
#include <QCheckBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QMetaEnum>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QTextLayout>
#include <QVBoxLayout>
#include <QWindow>

namespace {
constexpr int kWidgetMinWidth = 280;
constexpr int kContentMargin = 24;
constexpr int kButtonHeight = 32;
constexpr int kButtonSpacing = 6;

constexpr char kObjectName[] = "PEMessageBox";
constexpr char kTitleLabelName[] = "TitleLabel";
constexpr char kMsgLabelName[] = "MsgLabel";
constexpr char kClickButtonName[] = "ClickButton";
constexpr char kDefaultButtonName[] = "DefaultButton";
constexpr char kCheckButtonName[] = "CheckButton";

const QString& kStyleSheet() {
    static const QString s = QStringLiteral(R"(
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
    #ClickButton:hover { background-color: #454647; }
    #ClickButton:pressed { background-color: #535455; }
    #ClickButton:focus { outline: none; }
    #CheckButton {
      font-size: 11px;
      font-weight: 400;
      color: rgba(255, 255, 255, 0.75);
      background-color: transparent;
    }
    #CheckButton::indicator { width: 20px; height: 20px; }
    #CheckButton::indicator:checked { image: url(:/pico-dark/msgbox_checked); }
    #CheckButton::indicator:unchecked { image: url(:/pico-dark/msgbox_unchecked); }
    #DefaultButton {
      border-radius: 8px;
      font-size: 12px;
      font-weight: 500;
      color: rgba(255, 255, 255, 0.7);
      background-color: #564dff;
    }
    #DefaultButton:hover { background-color: #645bff; }
    #DefaultButton:pressed { background-color: #7169ff; }
    #DefaultButton:focus { outline: none; }
    #GraphicsCloseButton {
      outline: none;
      border-radius: 8px;
      font-weight: 500;
      font-size: 12px;
      color: rgba(255, 255, 255, 0.7);
      background-color: #FF454B;
    }
    #GraphicsCloseButton:hover {
      font-size: 12px;
      background-color: #FF5C62;
    }
    #GraphicsCloseButton:pressed {
      font-size: 12px;
      background-color: #E63E44;
    }
  )");
    return s;
}
}  // namespace

// ---------------------------------------------------------------------------
// Construction / Destruction
// ---------------------------------------------------------------------------

PEMessageBox::PEMessageBox(QWidget* parent)
    : QDialog(nullptr), mAnchorWidget(parent) {
    init();
    if (parent) {
        connect(parent, &QObject::destroyed, this, [this]() { reject(); });
    }
}

PEMessageBox::PEMessageBox(Icon icon,
                           const QString& title,
                           const QString& text,
                           AlertButtons buttons,
                           QWidget* parent)
    : QDialog(nullptr), mAnchorWidget(parent) {
    init(title, text);
    setIcon(icon);
    setAllButtons(buttons);
    if (parent) {
        connect(parent, &QObject::destroyed, this, [this]() { reject(); });
    }
}

PEMessageBox::~PEMessageBox() = default;

void PEMessageBox::init(const QString& title, const QString& text) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::Dialog);
    setAttribute(Qt::WA_TranslucentBackground);

    mMainWidget = new QWidget(this);
    mMainWidget->setObjectName(QLatin1String(kObjectName));
    mMainWidget->installEventFilter(this);

    auto* thisLayout = new QVBoxLayout(this);
    thisLayout->setContentsMargins(0, 0, 0, 0);
    thisLayout->addWidget(mMainWidget);

    mIconLabel = new QLabel(mMainWidget);
    mIconLabel->setObjectName(QStringLiteral("IconLabel"));
    mIconLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    mIconLabel->setMinimumSize(32, 32);
    mIconLabel->setMaximumSize(32, 32);

    mTitleLabel = new QLabel(title, mMainWidget);
    mTitleLabel->setObjectName(QLatin1String(kTitleLabelName));
    mTitleLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    mTitleLabel->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);

    mMsgLabel = new QLabel(text, mMainWidget);
    mMsgLabel->setObjectName(QLatin1String(kMsgLabelName));
    mMsgLabel->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
    mMsgLabel->setWordWrap(true);

    QSizePolicy msgPolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    msgPolicy.setHeightForWidth(true);
    mMsgLabel->setSizePolicy(msgPolicy);

    mOriginalText = text;
    applyStyleSheet();
}

void PEMessageBox::applyStyleSheet() {
    setStyleSheet(kStyleSheet());
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

void PEMessageBox::setupLayout() {
    delete mMainWidget->layout();

    auto* mainLayout = new QVBoxLayout(mMainWidget);
    mainLayout->setContentsMargins(kContentMargin, kContentMargin,
                                   kContentMargin, kContentMargin);
    mainLayout->setObjectName(QStringLiteral("pemsgbox_mainLayout"));
    mainLayout->setSizeConstraint(QLayout::SetNoConstraint);

    const bool hasIcon = mIconLabel && !mIconLabel->pixmap().isNull();
    if (hasIcon) {
        auto* iconLayout = new QHBoxLayout;
        iconLayout->setContentsMargins(0, 0, 0, 0);
        iconLayout->addStretch();
        iconLayout->addWidget(mIconLabel);
        iconLayout->addStretch();

        mainLayout->addSpacerItem(new QSpacerItem(0, 6, QSizePolicy::Minimum,
                                                  QSizePolicy::Fixed));
        mainLayout->addLayout(iconLayout);
        mainLayout->addSpacerItem(new QSpacerItem(0, 16, QSizePolicy::Minimum,
                                                  QSizePolicy::Fixed));
    }

    mainLayout->addWidget(mTitleLabel);
    mainLayout->addSpacerItem(
            new QSpacerItem(0, 8, QSizePolicy::Minimum, QSizePolicy::Fixed));
    mainLayout->addWidget(mMsgLabel);

    if (mCheckBox) {
        mainLayout->addSpacerItem(new QSpacerItem(0, 10, QSizePolicy::Minimum,
                                                  QSizePolicy::Fixed));
        mainLayout->addWidget(mCheckBox);
        mainLayout->addSpacerItem(new QSpacerItem(0, 10, QSizePolicy::Minimum,
                                                  QSizePolicy::Fixed));
    } else {
        mainLayout->addSpacerItem(new QSpacerItem(0, 16, QSizePolicy::Minimum,
                                                  QSizePolicy::Fixed));
    }

    const int buttonCount = mButtonList.count();
    if (buttonCount > 0) {
        auto* buttonLayout = new QHBoxLayout;
        buttonLayout->setContentsMargins(0, 0, 0, 0);
        for (int i = 0; i < buttonCount; ++i) {
            if (i != 0) {
                buttonLayout->addSpacerItem(
                        new QSpacerItem(kButtonSpacing, 0, QSizePolicy::Fixed,
                                        QSizePolicy::Minimum));
            }
            buttonLayout->addWidget(mButtonList.at(i));
        }
        mainLayout->addLayout(buttonLayout);
    }

    ensurePolished();

    const auto children = mMainWidget->findChildren<QWidget*>();
    for (QWidget* child : children) {
        if (!qobject_cast<QPushButton*>(child) &&
            !qobject_cast<QCheckBox*>(child)) {
            child->setAttribute(Qt::WA_TransparentForMouseEvents);
        }
    }

    updateSize();
}

// ---------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------

QPushButton* PEMessageBox::createButton(const QString& text,
                                        AlertButton alertButton) {
    auto* button = new QPushButton(text, mMainWidget);
    button->setObjectName(QLatin1String(kClickButtonName));
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    button->setMinimumHeight(kButtonHeight);
    button->setMaximumHeight(kButtonHeight);
    connect(button, &QPushButton::clicked, this,
            &PEMessageBox::onButtonClicked);
    mButtonHash.insert(button, alertButton);
    return button;
}

void PEMessageBox::setAllButtons(AlertButtons buttons) {
    qDeleteAll(mButtonList);
    mButtonList.clear();
    mButtonHash.clear();

    const QMetaEnum metaEnum = QMetaEnum::fromType<AlertButton>();
    for (int i = 0; i < metaEnum.keyCount(); ++i) {
        const int value = metaEnum.value(i);
        const QByteArray key = QByteArray(metaEnum.key(i));

        if (key == "NoButton" || key == "Escape" || key == "FirstButton" ||
            key == "LastButton") {
            continue;
        }

        auto ab = static_cast<AlertButton>(value);
        if (!(buttons & ab))
            continue;

        const QString text = QString::fromLatin1(metaEnum.valueToKey(value));
        mButtonList.append(createButton(text, ab));
    }

    setupLayout();
}

PEMessageBox::AlertButtons PEMessageBox::alertButtons() const {
    AlertButtons total = NoButton;
    for (auto it = mButtonHash.constBegin(); it != mButtonHash.constEnd(); ++it)
        total |= it.value();
    return total;
}

PEMessageBox::AlertButton PEMessageBox::alertButton(
        QAbstractButton* button) const {
    auto* pb = qobject_cast<QPushButton*>(button);
    return pb ? mButtonHash.value(pb, NoButton) : NoButton;
}

QAbstractButton* PEMessageBox::button(AlertButton which) const {
    return mButtonHash.key(which, nullptr);
}

QPushButton* PEMessageBox::defaultButton() const {
    return mDefaultButton;
}

void PEMessageBox::setDefaultButton(QPushButton* button) {
    if (!mButtonList.contains(button))
        return;

    if (mDefaultButton && mDefaultButton != button) {
        mDefaultButton->setObjectName(QLatin1String(kClickButtonName));
        mDefaultButton->setDefault(false);
        style()->polish(mDefaultButton);
    }

    mDefaultButton = button;
    button->setObjectName(QLatin1String(kDefaultButtonName));
    button->setDefault(true);
    button->setFocus();
    style()->polish(button);
}

void PEMessageBox::setDefaultButton(AlertButton button) {
    auto* pb = qobject_cast<QPushButton*>(mButtonHash.key(button, nullptr));
    if (pb)
        setDefaultButton(pb);
}

QAbstractButton* PEMessageBox::clickedButton() const {
    return mClickedButton;
}

void PEMessageBox::onButtonClicked() {
    auto* sndObj = qobject_cast<QPushButton*>(sender());
    if (!sndObj)
        return;

    mClickedButton = sndObj;

    const auto it = mButtonHash.constFind(sndObj);
    if (it == mButtonHash.constEnd())
        return;

    const AlertButton btn = it.value();
    switch (btn) {
        case Yes:
        case Ok:
            emit accepted();
            break;
        case No:
        case Cancel:
            emit rejected();
            break;
        default:
            break;
    }

    emit buttonClicked(sndObj);
    QDialog::done(btn);
}

// ---------------------------------------------------------------------------
// Properties
// ---------------------------------------------------------------------------

void PEMessageBox::open(QObject* receiver, const char* member) {
    disconnect(mOpenConnection);
    mOpenConnection = connect(this, SIGNAL(buttonClicked(QAbstractButton*)),
                              receiver, member);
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
    return mOriginalText;
}

void PEMessageBox::setText(const QString& text) {
    mOriginalText = text;
    mMsgLabel->setText(text);
    setupLayout();
}

PEMessageBox::Icon PEMessageBox::icon() const {
    return mIcon;
}

void PEMessageBox::setIcon(Icon icon) {
    QIcon tmpIcon;
    switch (icon) {
        case Information:
            tmpIcon = QIcon(QStringLiteral(":/pico-dark/msgbox_info"));
            break;
        case Warning:
            tmpIcon = QIcon(QStringLiteral(":/pico-dark/msgbox_warn"));
            break;
        case Critical:
            tmpIcon = QIcon(QStringLiteral(":/pico-dark/msgbox_error"));
            break;
        case Question:
            tmpIcon = QIcon(QStringLiteral(":/pico-dark/msgbox_question"));
            break;
        default:
            break;
    }

    setIconPixmap(tmpIcon.pixmap(32, 32));
    mIcon = icon;
}

QPixmap PEMessageBox::iconPixmap() const {
    return (mIconLabel && !mIconLabel->pixmap().isNull()) ? mIconLabel->pixmap()
                                                          : QPixmap();
}

void PEMessageBox::setIconPixmap(const QPixmap& pixmap) {
    mIconLabel->setPixmap(pixmap);
    mIcon = NoIcon;
    setupLayout();
}

void PEMessageBox::setCheckBox(QCheckBox* cb) {
    if (cb == mCheckBox)
        return;

    if (mCheckBox) {
        mCheckBox->hide();
        if (mMainWidget->layout())
            mMainWidget->layout()->removeWidget(mCheckBox);
        if (mCheckBox->parentWidget() == mMainWidget)
            mCheckBox->setParent(nullptr);
    }

    mCheckBox = cb;

    if (mCheckBox) {
        mCheckBox->setObjectName(QLatin1String(kCheckButtonName));
        QSizePolicy sp = mCheckBox->sizePolicy();
        sp.setHorizontalPolicy(QSizePolicy::MinimumExpanding);
        mCheckBox->setSizePolicy(sp);
        mCheckBox->setFixedHeight(20);
    }

    setupLayout();
}

QCheckBox* PEMessageBox::checkBox() const {
    return mCheckBox;
}

void PEMessageBox::setWordWrap(bool wrap) {
    if (mMsgLabel->wordWrap() == wrap)
        return;
    mMsgLabel->setWordWrap(wrap);
    setupLayout();
}

bool PEMessageBox::wordWrap() const {
    return mMsgLabel->wordWrap();
}

// ---------------------------------------------------------------------------
// Size Calculation
// ---------------------------------------------------------------------------

int PEMessageBox::layoutMinimumWidth() {
    mMainWidget->layout()->activate();
    layout()->activate();
    return layout()->totalMinimumSize().width();
}

void PEMessageBox::updateSize() {
    if (mUpdatingSize)
        return;
    mUpdatingSize = true;

    mMsgLabel->setText(mOriginalText);
    mMsgLabel->setMinimumSize(0, 0);
    mMsgLabel->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);

    const QSize screenSize =
            screen() ? screen()->availableGeometry().size() : QSize(1920, 1080);
    int hardLimit = screenSize.width() - 480;
    if (screenSize.width() <= 1024)
        hardLimit = screenSize.width();
    int softLimit = qMin(screenSize.width() / 2, 330);
    softLimit = qMax(softLimit, kWidgetMinWidth);
    hardLimit = qMax(hardLimit, softLimit);

    const bool useWordWrap = mMsgLabel->wordWrap();
    QSizePolicy sp = mMsgLabel->sizePolicy();
    sp.setHeightForWidth(useWordWrap);
    mMsgLabel->setSizePolicy(sp);

    int width;
    if (useWordWrap) {
        mMsgLabel->setWordWrap(false);
        width = layoutMinimumWidth();
        mMsgLabel->setWordWrap(true);

        if (width > softLimit) {
            width = qMax(softLimit, layoutMinimumWidth());
            if (width > hardLimit)
                width = hardLimit;
        }
    } else {
        width = layoutMinimumWidth();
        if (width > hardLimit) {
            width = hardLimit;
            const QMargins m = mMainWidget->layout()->contentsMargins();
            const int labelWidth = width - m.left() - m.right();
            mMsgLabel->setText(elidedText(mMsgLabel->font(), mOriginalText,
                                          labelWidth, 1));
        }
    }

    width = qMax(width, kWidgetMinWidth);

    if (mExplicitWidth > 0)
        width = mExplicitWidth;

    layout()->activate();
    const int height = layout()->hasHeightForWidth()
                               ? layout()->totalHeightForWidth(width)
                               : layout()->totalMinimumSize().height();

    setFixedSize(width, height);
    QCoreApplication::removePostedEvents(this, QEvent::LayoutRequest);
    mUpdatingSize = false;
}

void PEMessageBox::centerOnWidget(QWidget* target) {
    if (!target) {
        return;
    }

    const QPoint anchorCenter = target->mapToGlobal(target->rect().center());
    QRect dialogGeometry = frameGeometry();
    dialogGeometry.moveCenter(anchorCenter);
    move(dialogGeometry.topLeft());
}

// ---------------------------------------------------------------------------
// Text Elision
// ---------------------------------------------------------------------------

QString PEMessageBox::elidedText(const QFont& font,
                                 const QString& text,
                                 int maxWidth,
                                 int maxLines) {
    QFontMetrics fm(font);
    QStringList lines;
    lines.reserve(maxLines);

    QString remaining = text;
    while (!remaining.isEmpty() && lines.size() < maxLines) {
        const bool isLastLine = (lines.size() == maxLines - 1);
        QString line = fm.elidedText(remaining, Qt::ElideRight, maxWidth);

        if (line.length() >= remaining.length() || isLastLine) {
            lines.append(line);
            break;
        }

        line.chop(1);
        const int consumed = line.length() + 1;
        lines.append(line + remaining.at(line.length()));
        remaining = remaining.mid(consumed);
    }

    return lines.join(QLatin1Char('\n'));
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------

bool PEMessageBox::event(QEvent* e) {
    bool result = QDialog::event(e);
    if (e->type() == QEvent::LayoutRequest)
        updateSize();
    return result;
}

bool PEMessageBox::eventFilter(QObject* watched, QEvent* event) {
    if (watched == mMainWidget && event->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton && windowHandle()) {
            windowHandle()->startSystemMove();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void PEMessageBox::showEvent(QShowEvent* event) {
    updateSize();

    if (mAnchorWidget) {
        centerOnWidget(mAnchorWidget);
    }

    QDialog::showEvent(event);
}

void PEMessageBox::closeEvent(QCloseEvent* e) {
    if (!mDetectedEscapeKey) {
        e->ignore();
        return;
    }
    mDetectedEscapeKey = false;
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

void PEMessageBox::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);

    if (mUpdatingSize || !mMsgLabel || !mMainWidget->layout())
        return;

    const int newWidth = event->size().width();
    const int oldWidth = event->oldSize().width();
    if (oldWidth == newWidth || newWidth <= 0)
        return;

    mExplicitWidth = newWidth;
    mUpdatingSize = true;

    mMsgLabel->setText(mOriginalText);
    mMsgLabel->setMinimumSize(0, 0);
    mMsgLabel->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);

    if (!mMsgLabel->wordWrap()) {
        const QMargins m = mMainWidget->layout()->contentsMargins();
        const int labelWidth = newWidth - m.left() - m.right();
        QFontMetrics fm(mMsgLabel->font(), mMsgLabel);
        if (fm.horizontalAdvance(mOriginalText) > labelWidth)
            mMsgLabel->setText(elidedText(mMsgLabel->font(), mOriginalText,
                                          labelWidth, 1));
    }

    QSizePolicy sp = mMsgLabel->sizePolicy();
    sp.setHeightForWidth(mMsgLabel->wordWrap());
    mMsgLabel->setSizePolicy(sp);

    layout()->activate();
    const int height = layout()->hasHeightForWidth()
                               ? layout()->totalHeightForWidth(newWidth)
                               : layout()->totalMinimumSize().height();
    setFixedHeight(height);
    mUpdatingSize = false;
}

// ---------------------------------------------------------------------------
// Static Convenience Functions
// ---------------------------------------------------------------------------

static PEMessageBox::AlertButton showMessageBox(
        QWidget* parent,
        PEMessageBox::Icon icon,
        const QString& title,
        const QString& text,
        PEMessageBox::AlertButtons buttons,
        PEMessageBox::AlertButton defaultButton) {
    PEMessageBox msgBox(icon, title, text, buttons, parent);
    if (auto* btn = qobject_cast<QPushButton*>(msgBox.button(defaultButton))) {
        msgBox.setDefaultButton(btn);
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
