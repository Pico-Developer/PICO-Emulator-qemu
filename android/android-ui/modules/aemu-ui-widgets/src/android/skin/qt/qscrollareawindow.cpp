/*
 * QScrollAreaWindow implementation for custom container window layout, title
 * bar, and rounded-corner behavior
 *
 * Copyright 2026 ByteDance Ltd. All rights reserved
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

#include "qscrollareawindow.h"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QScreen>
#include <QStyle>
#if QT_VERSION < 0x060000
#include <QDesktopWidget>
#endif
#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
void repolish(QWidget* widget) {
    if (!widget) {
        return;
    }
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

#if defined(Q_OS_WIN)
using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwcpDoNotRound = 1;
constexpr DWORD kDwmwcpRound = 2;

void setRoundedCornersWin(HWND hwnd, bool enabled) {
    if (!hwnd) {
        return;
    }

    static DwmSetWindowAttributeFn fn = []() -> DwmSetWindowAttributeFn {
        HMODULE dwmApi = ::LoadLibraryW(L"dwmapi.dll");
        if (!dwmApi) {
            return nullptr;
        }
        return reinterpret_cast<DwmSetWindowAttributeFn>(
                ::GetProcAddress(dwmApi, "DwmSetWindowAttribute"));
    }();

    if (!fn) {
        return;
    }

    const DWORD pref = enabled ? kDwmwcpRound : kDwmwcpDoNotRound;
    fn(hwnd, kDwmwaWindowCornerPreference, &pref, sizeof(pref));
}
#endif

constexpr char kWidgetMain[] = "WidgetMain";
constexpr char kWidgetTitleBar[] = "WidgetTitleBar";
constexpr char kBtnLogoIcon[] = "BtnLogoIcon";
constexpr char kLabelTitle[] = "LabelTitle";
constexpr char kVisibleProp[] = "IsVisible";
constexpr char kStyleNameProp[] = "SawType";
constexpr char kMaxBtnProp[] = "IsMaximum";
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
const QSize kDefaultSize(46, 32);
constexpr char kWidgetMenu[] = "WinWidgetMenu";
constexpr char kMinBtnName[] = "WinMinBtn";
constexpr char kMaxBtnName[] = "WinMaxBtn";
constexpr char kCloseBtnName[] = "WinCloseBtn";
#elif defined(Q_OS_MAC)
const QSize kDefaultSize(17, 17);
constexpr char kMenuHoverProp[] = "IsHovered";
constexpr char kWidgetMenu[] = "MacWidgetMenu";
constexpr char kMinBtnName[] = "MacMinBtn";
constexpr char kMaxBtnName[] = "MacMaxBtn";
constexpr char kCloseBtnName[] = "MacCloseBtn";
#endif
}  // namespace

QScrollAreaWindow::QScrollAreaWindow(QWidget* parent) : QScrollArea(parent) {
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setAttribute(Qt::WA_StyledBackground, true);

    // This widget acts as the "container window" for the UI. We keep the title
    // bar as a normal widget so we can implement custom dragging/resizing and
    // rounded corners consistently across platforms.
    init();
    setupLayout();
    setMinimumSize(10, 10);
    setQtStyleSheet();

    installEventFilter(this);
    setWindowIcon(QIcon(":/pico-dark/window_icon"));

    mUpdateCoalesceTimer.setSingleShot(true);
    connect(&mUpdateCoalesceTimer, &QTimer::timeout, this,
            &QScrollAreaWindow::performWindowUpdate);

    // Installs frameless move/resize handling on this scroll area and its
    // descendants. The helper is responsible for edge/corner resizing, title
    // bar dragging, and maximize/restore toggling.
    mFramelessHelper = new QFramelessHelper(this, true, this);
    mFramelessHelper->setPadding(8);
    mFramelessHelper->setTitleBar(mWidgetTitleBar);
    connect(mFramelessHelper, &QFramelessHelper::maximizedChanged, this,
            &QScrollAreaWindow::onMaximizedChanged);
}

QScrollAreaWindow::QScrollAreaWindow(const QString& title, QWidget* parent)
    : QScrollAreaWindow(parent) {
    setWindowTitle(title);
}

#if defined(Q_OS_WIN)
QScrollAreaWindow::QScrollAreaWindow(const QString& title,
                                     const QIcon& icon,
                                     QWidget* parent)
    : QScrollAreaWindow(title, parent) {
    if (!icon.isNull()) {
        setWindowIcon(icon);
    }
}
#endif

void QScrollAreaWindow::applyMaximizedStyle(bool maximized) {
    if (mBtnMenuMax) {
        mBtnMenuMax->setProperty(kMaxBtnProp, maximized);
        repolish(mBtnMenuMax);
    }

    if (mBtnMenuClose) {
        mBtnMenuClose->setProperty(kMaxBtnProp, maximized);
        repolish(mBtnMenuClose);
    }

    if (mWidgetTitleBar) {
        mWidgetTitleBar->setProperty(kMaxBtnProp, maximized);
        repolish(mWidgetTitleBar);
    }

    if (mWidgetMain) {
        mWidgetMain->setProperty(kMaxBtnProp, maximized);
        repolish(mWidgetMain);
    }

    ensurePolished();
    update();
}

void QScrollAreaWindow::setSizePolicy(QWidget* w,
                                      QSizePolicy::Policy h,
                                      QSizePolicy::Policy v) {
    if (!w) {
        return;
    }
    QSizePolicy sizePolicy(h, v);
    sizePolicy.setHorizontalStretch(0);
    sizePolicy.setVerticalStretch(0);
    sizePolicy.setHeightForWidth(w->sizePolicy().hasHeightForWidth());
    w->setSizePolicy(sizePolicy);
}

QPushButton* QScrollAreaWindow::createButton(const QString& name,
                                             const QSize& size) {
    QPushButton* button = new QPushButton;
    button->setObjectName(name);
    button->setProperty(kVisibleProp, true);
    button->setProperty(kStyleNameProp, name);
    button->setFixedSize(size);
    button->setFlat(true);
    button->setCursor(QCursor(Qt::ArrowCursor));
    setSizePolicy(button, QSizePolicy::Fixed, QSizePolicy::Fixed);
    return button;
}

void QScrollAreaWindow::init(const QString& title, const QIcon& icon) {
#if defined(Q_OS_WIN)
    initWindowIcon(icon);
#else
    Q_UNUSED(icon)
#endif

    initWindowTitle(title);
    initMaxMinCloseButtons();
}

void QScrollAreaWindow::initWindowIcon(const QIcon& icon) {
    mBtnLogo = createButton(kBtnLogoIcon, QSize(24, 24));
    mBtnLogo->setIcon(icon);
    mBtnLogo->setIconSize(QSize(20, 20));
}

void QScrollAreaWindow::initWindowTitle(const QString& text) {
    mLabelTitle = new QLabel(text);
    mLabelTitle->setObjectName(kLabelTitle);
    mLabelTitle->setProperty(kStyleNameProp, kLabelTitle);
    setSizePolicy(mLabelTitle, QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void QScrollAreaWindow::initMaxMinCloseButtons() {
    mBtnMenuClose = createButton(kCloseBtnName, kDefaultSize);
    mBtnMenuMin = createButton(kMinBtnName, kDefaultSize);
    mBtnMenuMax = createButton(kMaxBtnName, kDefaultSize);
    mBtnMenuMax->setProperty(kMaxBtnProp, false);

    connect(mBtnMenuMin, &QPushButton::clicked, this,
            &QScrollAreaWindow::onBtnMenuMinClicked);
    connect(mBtnMenuMax, &QPushButton::clicked, this,
            &QScrollAreaWindow::onBtnMenuMaxClicked);
    connect(mBtnMenuClose, &QPushButton::clicked, this,
            &QScrollAreaWindow::onBtnMenuCloseClicked);
}

void QScrollAreaWindow::setupMenuLayout() {
    mWidgetMenu = new QWidget;
    mWidgetMenu->setObjectName(kWidgetMenu);
    mWidgetMenu->setProperty(kStyleNameProp, kWidgetMenu);
    mWidgetMenu->setMinimumSize(QSize(0, 0));
    mWidgetMenu->setMaximumSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
    mWidgetMenu->installEventFilter(this);
    setSizePolicy(mWidgetMenu, QSizePolicy::Preferred, QSizePolicy::Preferred);

    QHBoxLayout* menuLayout = new QHBoxLayout(mWidgetMenu);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    menuLayout->setSpacing(0);
    menuLayout->setContentsMargins(0, 0, 0, 0);
    menuLayout->addWidget(mBtnMenuMin);
    menuLayout->addWidget(mBtnMenuMax);
    menuLayout->addWidget(mBtnMenuClose);
#elif defined(Q_OS_MAC)
    menuLayout->setSpacing(5);
    menuLayout->setContentsMargins(2, 0, 0, 0);
    menuLayout->addWidget(mBtnMenuClose);
    menuLayout->addWidget(mBtnMenuMin);
    menuLayout->addWidget(mBtnMenuMax);
#endif
}

void QScrollAreaWindow::setupTitleBarLayout() {
    mWidgetTitleBar = new QWidget;
    mWidgetTitleBar->setObjectName(kWidgetTitleBar);
    mWidgetTitleBar->setProperty(kStyleNameProp, kWidgetTitleBar);
    mWidgetTitleBar->setMinimumSize(QSize(0, 32));
    mWidgetTitleBar->setMaximumSize(QSize(QWIDGETSIZE_MAX, 32));
    setSizePolicy(mWidgetTitleBar, QSizePolicy::Preferred, QSizePolicy::Fixed);

    QHBoxLayout* titleBarLayout = new QHBoxLayout(mWidgetTitleBar);
    titleBarLayout->setSpacing(10);
    titleBarLayout->setContentsMargins(2, 0, 2, 0);

#if defined(Q_OS_WIN)
    titleBarLayout->addWidget(mBtnLogo);
    titleBarLayout->addWidget(mLabelTitle);
    titleBarLayout->addWidget(mWidgetMenu);
#elif defined(Q_OS_LINUX)
    int initWidth = kDefaultSize.width() * 3;
    mLabelTitle->setAlignment(Qt::AlignCenter);
    titleBarLayout->addSpacing(initWidth);
    titleBarLayout->addWidget(mLabelTitle);
    titleBarLayout->addWidget(mWidgetMenu);
#elif defined(Q_OS_MAC)
    titleBarLayout->addWidget(mWidgetMenu);
    titleBarLayout->addStretch(0);
    mLabelTitle->setAlignment(Qt::AlignCenter);
    titleBarLayout->addWidget(mLabelTitle);
    titleBarLayout->addStretch(0);
    // 10 = spacing(5) * button_size(3)-1, 2=left_padding
    int initWidth = kDefaultSize.width() * 3 + 10 + 2;
    titleBarLayout->addSpacing(initWidth);
#endif
}

void QScrollAreaWindow::setupMainLayout() {
    mWidgetMain = new QWidget;
    mWidgetMain->setObjectName(kWidgetMain);
    mWidgetMain->setProperty(kStyleNameProp, kWidgetMain);
    mWidgetMain->setAttribute(Qt::WA_StyledBackground, true);

    QVBoxLayout* mainLayout = new QVBoxLayout(mWidgetMain);
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->addWidget(mWidgetTitleBar, 0);
    mWidgetCentral = new QWidget;
    setSizePolicy(mWidgetCentral, QSizePolicy::Expanding,
                  QSizePolicy::Expanding);
    mainLayout->addWidget(mWidgetCentral, 1);
    mainLayout->addStretch(0);
}

void QScrollAreaWindow::setupLayout() {
    setupMenuLayout();
    setupTitleBarLayout();
    setupMainLayout();
    setWidget(mWidgetMain);
}

void QScrollAreaWindow::setQtStyleSheet() {
    QStringList qss;
    qss << "QScrollArea{background-color:#232426;}";
    qss << "QScrollArea QWidget#qt_scrollarea_viewport{background-color:"
           "#232426;}";
    qss << "#WidgetMain{background-color:#232426;border-radius:9px;}";
    qss << "#WidgetMain[IsMaximum=true]{border-radius:0px;}";
    qss << "#WidgetTitleBar{background-color:#232426;}";
    qss << "#WidgetTitleBar{border-top-left-radius:9px;}";
    qss << "#WidgetTitleBar{border-top-right-radius:9px;}";
    qss << "#WidgetTitleBar[IsMaximum=true]{border-radius:0px;}";
    qss << "#LabelTitle{font-size:13px;font-weight:500;color:#ffffff;}";
    qss << "QPushButton{background-color:#232426; border:0px;}";
    qss << "#WinMinBtn{padding:6px;image:url(:/pico-dark/win_ssa_min_no);}";
    qss << "#WinMinBtn:hover{image:url(:/pico-dark/win_ssa_min);}";
    qss << "#WinMinBtn:hover{background-color:#151617;}";
    qss << "#WinMaxBtn{padding:6px;image:url(:/pico-dark/win_ssa_max_no);}";
    qss << "#WinMaxBtn:hover{background-color:#151617;}";
    qss << "#WinMaxBtn:hover{image:url(:/pico-dark/win_ssa_max);}";
    qss << "#WinMaxBtn[IsMaximum=true]{image:url(:/pico-dark/"
           "win_ssa_restore_no);}";
    qss << "#WinMaxBtn[IsMaximum=true]:hover{image:url(:/pico-dark/"
           "win_ssa_restore);}";
    qss << "#WinCloseBtn{padding:6px;border-top-right-radius:8px;}";
    qss << "#WinCloseBtn[IsMaximum=true]{border-radius:0px;}";
    qss << "#WinCloseBtn{image:url(:/pico-dark/win_ssa_close_no);}";
    qss << "#WinCloseBtn:hover{background-color:#151617;}";
    qss << "#WinCloseBtn:hover{image:url(:/pico-dark/win_ssa_close);}";
    qss << "#MacMinBtn:hover{background-color:transparent;}";
    qss << "#MacMinBtn{image:url(:/pico-dark/mac_ssa_min_no);}";
    qss << "#MacMinBtn[IsHovered=true]{image:url(:/pico-dark/mac_ssa_min);}";
    qss << "#MacCloseBtn:hover{background-color:transparent;}";
    qss << "#MacCloseBtn{image:url(:/pico-dark/mac_ssa_close_no);}";
    qss << "#MacCloseBtn[IsHovered=true]{image:url(:/pico-dark/"
           "mac_ssa_close);}";
    qss << "#MacMaxBtn:hover{background-color:transparent;}";
    qss << "#MacMaxBtn{image:url(:/pico-dark/mac_ssa_max_no);}";
    qss << "#MacMaxBtn[IsHovered=true][IsMaximum=false]{image:url(:/pico-dark/"
           "mac_ssa_max);}";
    qss << "#MacMaxBtn[IsHovered=true][IsMaximum=true]{image:url(:/pico-dark/"
           "mac_ssa_restore);}";
    this->setStyleSheet(qss.join(""));
}

void QScrollAreaWindow::onBtnMenuMinClicked() {
    if (mFramelessHelper) {
        mFramelessHelper->showMinimized();
    }
}

void QScrollAreaWindow::onBtnMenuMaxClicked() {
    if (mFramelessHelper) {
        mFramelessHelper->toggleMaximizedNormal();
    }
}

void QScrollAreaWindow::onBtnMenuCloseClicked() {
    closeWindow();
}

void QScrollAreaWindow::onMaximizedChanged(bool max) {
    // Capture the visual state first so style, geometry restore, and window
    // corner updates all observe the same maximize flag.
    syncMaximizedState(max);
    if (max) {
        this->showWindowMaximized();
    } else {
        this->showWindowNormal();
        if (mWindowLastRect.isValid()) {
            this->setGeometry(mWindowLastRect);
        }
    }
    requestWindowUpdate();
}

bool QScrollAreaWindow::eventFilter(QObject* watched, QEvent* event) {
#if defined(Q_OS_MAC)
    auto polishButtons = [this]() {
        mBtnMenuClose->style()->unpolish(mBtnMenuClose);
        mBtnMenuClose->style()->polish(mBtnMenuClose);
        mBtnMenuMin->style()->unpolish(mBtnMenuMin);
        mBtnMenuMin->style()->polish(mBtnMenuMin);
        mBtnMenuMax->style()->unpolish(mBtnMenuMax);
        mBtnMenuMax->style()->polish(mBtnMenuMax);
    };

    if (watched == mWidgetMenu && event->type() == QEvent::Enter) {
        mBtnMenuMin->setProperty(kMenuHoverProp, true);
        mBtnMenuMax->setProperty(kMenuHoverProp, true);
        mBtnMenuClose->setProperty(kMenuHoverProp, true);
        polishButtons();
    }
    if (watched == mWidgetMenu && event->type() == QEvent::Leave) {
        mBtnMenuMin->setProperty(kMenuHoverProp, false);
        mBtnMenuMax->setProperty(kMenuHoverProp, false);
        mBtnMenuClose->setProperty(kMenuHoverProp, false);
        polishButtons();
    }
#elif defined(Q_OS_WIN)
    if (watched == this && QEvent::WindowIconChange == event->type()) {
        updateWindowIcon(this->windowIcon());
    }
#endif
    if (watched == this && QEvent::Show == event->type()) {
        // Apply the initial corner preference before the first interactive
        // updates so the window does not briefly appear with stale corners.
        applyWindowCornerPreference();
    }

    if (watched == this &&
        (QEvent::Move == event->type() || QEvent::Resize == event->type())) {
        if (!mIsMaximized) {
            mWindowLastRect = geometry();
        }
        if (isVisible()) {
            requestWindowUpdate();
        }
    }

    if (watched == this && (QEvent::Resize == event->type() ||
                            QEvent::WindowTitleChange == event->type())) {
        updateWindowTitle(this->windowTitle());
    }

    if (watched == this && QEvent::MouseButtonRelease == event->type()) {
        requestWindowUpdate();
    }

    return QScrollArea::eventFilter(watched, event);
}

QSize QScrollAreaWindow::sizeHint() const {
    return QSize(400, 432);
}

void QScrollAreaWindow::updateWindowIcon(const QIcon& icon, const QSize& size) {
    if (mBtnLogo) {
        mBtnLogo->setIcon(icon);
        mBtnLogo->setIconSize(size);
    }
}

void QScrollAreaWindow::updateWindowTitle(const QString& text) {
    if (!mLabelTitle) {
        return;
    }

    const int maxWidth = std::max(0, width() - 140);
    QFontMetrics fm(mLabelTitle->font());
    QString newText = fm.elidedText(text, Qt::ElideRight, maxWidth);
    mLabelTitle->setText(newText);
}

void QScrollAreaWindow::setCentralWidget(QWidget* widget) {
    if (!widget || widget == mWidgetCentral || !mWidgetMain) {
        return;
    }

    QVBoxLayout* layout = qobject_cast<QVBoxLayout*>(mWidgetMain->layout());
    if (!layout) {
        return;
    }

    QWidget* oldCentral = mWidgetCentral;
    if (oldCentral) {
        layout->replaceWidget(oldCentral, widget);
        oldCentral->hide();
    } else {
        layout->addWidget(widget);
    }
    layout->setStretchFactor(widget, 1);
    widget->show();
    mWidgetCentral = widget;
}

void QScrollAreaWindow::showWindowMaximized() {
    this->showMaximized();
}

void QScrollAreaWindow::showWindowNormal() {
    this->showNormal();
}

void QScrollAreaWindow::closeWindow() {
    this->close();
}

void QScrollAreaWindow::syncMaximizedState(bool maximized) {
    if (maximized && !mIsMaximized) {
        // Preserve the last normal geometry so a custom restore returns to the
        // exact pre-maximize bounds instead of relying on the platform state.
        mWindowLastRect = geometry();
    }

    mIsMaximized = maximized;
    applyMaximizedStyle(maximized);
}

void QScrollAreaWindow::applyWindowCornerPreference() {
#if defined(Q_OS_WIN)
    // Use DWM window corner preference when available (Windows 11+). This
    // avoids layered windows and plays well with native child surfaces.
    const bool shouldRound = !mIsMaximized;
    if (mHasAppliedCornerPreference && mAppliedRoundedCorners == shouldRound) {
        return;
    }
    setRoundedCornersWin(reinterpret_cast<HWND>(winId()), shouldRound);
    mHasAppliedCornerPreference = true;
    mAppliedRoundedCorners = shouldRound;
#endif
}

void QScrollAreaWindow::requestWindowUpdate() {
    if (!mUpdateCoalesceTimer.isActive()) {
        // Coalesce bursts of move/resize notifications into one repaint and
        // one DWM corner-preference update on the next event-loop turn.
        mUpdateCoalesceTimer.start(0);
    }
}

void QScrollAreaWindow::performWindowUpdate() {
    applyWindowCornerPreference();
    if (QWidget* vp = viewport()) {
        vp->update();
    } else {
        update();
    }
}
