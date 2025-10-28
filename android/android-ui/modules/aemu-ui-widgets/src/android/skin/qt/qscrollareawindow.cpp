#include "qscrollareawindow.h"

#include <QApplication>
#include <QDebug>
#include <QEvent>
#include <QScreen>
#include <QStyle>
#if QT_VERSION < 0x060000
#include <QDesktopWidget>
#endif

static const char kWidgetMain[] = "WidgetMain";
static const char kWidgetTitleBar[] = "WidgetTitleBar";
static const char kBtnLogoIcon[] = "BtnLogoIcon";
static const char kLabelTitle[] = "LabelTitle";
static const char kVisibleProp[] = "IsVisible";
static const char kStyleNameProp[] = "SawType";
static const char kMaxBtnProp[] = "IsMaximum";
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
static const QSize kDefaultSize(46, 32);
static const char kWidgetMenu[] = "WinWidgetMenu";
static const char kMinBtnName[] = "WinMinBtn";
static const char kMaxBtnName[] = "WinMaxBtn";
static const char kCloseBtnName[] = "WinCloseBtn";
#elif defined(Q_OS_MAC)
static const QSize kDefaultSize(17, 17);
static const char kMenuHoverProp[] = "IsHovered";
static const char kWidgetMenu[] = "MacWidgetMenu";
static const char kMinBtnName[] = "MacMinBtn";
static const char kMaxBtnName[] = "MacMaxBtn";
static const char kCloseBtnName[] = "MacCloseBtn";
#endif

QScrollAreaWindow::QScrollAreaWindow(QWidget* parent) : QScrollArea(parent) {
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    init();
    setupLayout();
    setMinimumSize(10, 10);
    setQtStyleSheet();

    installEventFilter(this);
    setWindowIcon(QIcon(":/pico-dark/window_icon"));

    mFramelessHelper = new QFramelessHelper(this, true, this);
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

QScrollAreaWindow::~QScrollAreaWindow() {}

void QScrollAreaWindow::setSizePolicy(QWidget* w,
                                      QSizePolicy::Policy h,
                                      QSizePolicy::Policy v) {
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
    mWidgetMenu->setMaximumSize(QSize(16777215, 16777215));
    mWidgetMenu->installEventFilter(this);
    setSizePolicy(mWidgetMenu, QSizePolicy::Preferred, QSizePolicy::Preferred);

    QHBoxLayout* menuLayout = new QHBoxLayout;
    mWidgetMenu->setLayout(menuLayout);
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
    mWidgetTitleBar->setMaximumSize(QSize(16777215, 32));
    setSizePolicy(mWidgetTitleBar, QSizePolicy::Preferred, QSizePolicy::Fixed);

    QHBoxLayout* titleBarLayout = new QHBoxLayout;
    titleBarLayout->setSpacing(10);
    titleBarLayout->setContentsMargins(2, 0, 0, 2);
    mWidgetTitleBar->setLayout(titleBarLayout);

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

    QVBoxLayout* mainLayout = new QVBoxLayout;
    mainLayout->setSpacing(0);
    mainLayout->setContentsMargins(2, 2, 2, 2);
    mainLayout->setStretch(0, 1);
    mainLayout->setStretch(1, 1000);
    mainLayout->addWidget(mWidgetTitleBar);
    mWidgetCentral = new QWidget;  // Just placeholder
    mainLayout->addWidget(mWidgetCentral);
    mainLayout->addStretch();
    mWidgetMain->setLayout(mainLayout);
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
    qss << "#WidgetMain{background-color:#232426;border-radius:8px;}";
    qss << "#WidgetMain[IsMaximum=true]{border-radius:0px;}";
    qss << "#WidgetTitleBar{background-color:#232426;}";
    qss << "#WidgetTitleBar{border-top-left-radius:8px;}";
    qss << "#WidgetTitleBar{border-top-right-radius:8px;}";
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
    this->close();
}

void QScrollAreaWindow::onMaximizedChanged(bool max) {
    if (max) {
        mWindowLastRect = this->geometry();
        this->showWindowMaximized();
    } else {
        this->showWindowNormal();
        this->setGeometry(mWindowLastRect);
    }

    mBtnMenuMax->setProperty(kMaxBtnProp, max);
    mBtnMenuMax->style()->unpolish(mBtnMenuMax);
    mBtnMenuMax->style()->polish(mBtnMenuMax);

    mWidgetTitleBar->setProperty(kMaxBtnProp, max);
    mWidgetTitleBar->style()->unpolish(mWidgetTitleBar);
    mWidgetTitleBar->style()->polish(mWidgetTitleBar);

    mWidgetMain->setProperty(kMaxBtnProp, max);
    mWidgetMain->style()->unpolish(mWidgetMain);
    mWidgetMain->style()->polish(mWidgetMain);
    ensurePolished();
    this->update();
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
    if (QEvent::WindowIconChange == event->type()) {
        updateWindowIcon(this->windowIcon());
    }
#endif
    if (QEvent::Resize == event->type() ||
        QEvent::WindowTitleChange == event->type()) {
        updateWindowTitle(this->windowTitle());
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

    int maxWidth = this->width() - 140;
    QFontMetrics fm(mLabelTitle->font());
    QString newText = fm.elidedText(text, Qt::ElideRight, maxWidth);
    mLabelTitle->setText(newText);
}

void QScrollAreaWindow::setCentralWidget(QWidget* widget) {
    auto layout = (QVBoxLayout*)mWidgetMain->layout();
    layout->replaceWidget(mWidgetCentral, widget);
    mWidgetCentral->hide();
    mWidgetCentral = widget;
}

void QScrollAreaWindow::showWindowMaximized() {
    this->showMaximized();
}

void QScrollAreaWindow::showWindowNormal() {
    this->showNormal();
}
