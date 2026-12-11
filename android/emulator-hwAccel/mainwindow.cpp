#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "accel/logger.h"

#include <Windows.h>
#include <QTransform>

#include <QCoreApplication>
#include <QMouseEvent>
#include <QIcon>
#include <QPixmap>
#include <QUrl>
#include <QDesktopServices>

MainWindow::MainWindow(QWidget *parent)
    : QFrame(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setFixedSize(640, 320);
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_StyledBackground, true);

    ui->widget->installEventFilter(this);
    connect(ui->close_btn, &QPushButton::clicked, this, &MainWindow::onBtnCloseClicked);
    connect(ui->ok_btn, &QPushButton::clicked, this, &MainWindow::onOkBtnClicked);
    connect(ui->exit_btn, &QPushButton::clicked, this, &MainWindow::onExitBtnClicked);

    QIcon failIcon = QIcon(":/icon/action_fail.svg");
    QIcon successIcon = QIcon(":/icon/action_success.svg");

    QPixmap loadingPixmap(":/icon/action_loading.png");
    m_nLoadingPixmap = loadingPixmap.scaled(ui->icon_label->size(),
                                            Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_nFailPixmap = failIcon.pixmap(26, 26);
    m_nSuccessPixmap = successIcon.pixmap(26, 26);

    connect(&m_nLoadingTimer, &QTimer::timeout, this, &MainWindow::onRotateImage);
    m_nLoadingTimer.setInterval(50);
}

MainWindow::~MainWindow()
{
    delete ui;
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    QWidget* w = (QWidget*)watched;
    if (w != ui->widget) {
        return QFrame::eventFilter(watched, event);
    }

    QMouseEvent* mouseEvent = static_cast<QMouseEvent*>(event);
    if (mouseEvent->type() == QEvent::MouseButtonPress) {
        if (mouseEvent->button() == Qt::LeftButton) {
            mIsMousePressed = true;
            mMousePoint = mouseEvent->globalPos() - pos();
            setCursor(Qt::OpenHandCursor);
        }
    } else if (mouseEvent->type() == QEvent::MouseButtonRelease) {
        mIsMousePressed = false;
        setCursor(Qt::ArrowCursor);
    } else if (mouseEvent->type() == QEvent::MouseMove) {
        if (mIsMousePressed && (mouseEvent->buttons() & Qt::LeftButton)) {
            move((mouseEvent->globalPos() - mMousePoint).toPoint());
            return true;
        }
    }

    return QFrame::eventFilter(watched, event);
}

bool rebootSysytem() {
    HANDLE hToken;
    TOKEN_PRIVILEGES tkp;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        dprint("reboot system OpenProcessToken faile");
        return false;
    }

    LookupPrivilegeValue(NULL, SE_SHUTDOWN_NAME, &tkp.Privileges[0].Luid);
    tkp.PrivilegeCount = 1;
    tkp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

    AdjustTokenPrivileges(hToken, false, &tkp, 0, (PTOKEN_PRIVILEGES)NULL, 0);
    if (GetLastError() != ERROR_SUCCESS) {
        dprint("reboot system AdjustTokenPrivileges fail");
        return false;
    }

    if ( !ExitWindowsEx(EWX_REBOOT | EWX_FORCE, 0)) {
        dprint("reboot system ExitWindowsEx fail");
        return false;
    }
    return true;
}

void MainWindow::onBtnCloseClicked()
{
    this->close();
}

void MainWindow::onOkBtnClicked()
{
    if(m_nWinType == MainWindow::RUN_FOR_TIP_INSTALL_HYPERV) {
        emit requestHyperVOk();
    } else if(m_nWinType == MainWindow::RUN_FOR_TIP_OPEN_WEBSITE) {
        qApp->quit();
    } else {
        rebootSysytem();
    }
}

void MainWindow::onExitBtnClicked()
{
    qApp->quit();
}

void MainWindow::onRotateImage()
{
    static int angle = 0;
    if(angle >= 360) {
        angle = 0;
    }
    angle += 5;
    QTransform rotation;
    rotation.rotate(angle);

    QPixmap rotatedPixmap = m_nLoadingPixmap.transformed(rotation, Qt::SmoothTransformation);
    ui->icon_label->setPixmap(rotatedPixmap);
}

void MainWindow::setWindowType(WINDOW_TYPE type)
{
    m_nWinType = type;
}

void MainWindow::runAsAdminFail()
{
    QString tipText = tr("Run as admininstrators fail");
    if(m_nWinType == RUN_AS_ADMIN_FAIL_FOR_CLOSE_HYPERV) {
        dprint("mainWindow::run as admin fail for hyperv");
        tipText = tr("Run as admininstrators fail for close Hyper-V");
    } else if(m_nWinType == RUN_AS_ADMIN_FAIL_FOR_SETUP_HYPERV) {
        dprint("mainWindow::run as admin fail for  setup Hyper-V");
        tipText = tr("Run as admininstrators fail for setup Hyper-V");
    } else if(m_nWinType == RUN_AS_ADMIN_FAIL_FOR_INSTALL_AEHD) {
        dprint("mainWindow::run as admin fail for aehd");
        tipText = tr("Run as admininstrators fail for install AEHD");
    } else {
        dprint("mainWindow::run as admin fail");
    }

    ui->tip_label->setText(tipText);
    ui->ok_btn->setVisible(false);
    ui->exit_btn->setVisible(true);
    ui->exit_btn->setText(tr("Exit"));
    ui->icon_label->setPixmap(m_nFailPixmap);
    setExitCode(-1);
}

void MainWindow::beginDoAction()
{
    dprint("mainWindow::beginDoAction");
    QString tipText = "Unkown...";
    if(m_nWinType == RUN_AS_ADMIN_FOR_CLOSE_HYPERV) {
        tipText = tr("Closing Hyper-V...");
    } else if(m_nWinType == RUN_AS_ADMIN_FOR_SETUP_HYPERV) {
        tipText = tr("Install Hyper-V...");
    } else if(m_nWinType == RUN_AS_ADMIN_FOR_INSTALL_AEHD) {
        tipText = tr("Installing AEHD...");
    }

    ui->tip_label->setText(tipText);
    ui->ok_btn->setVisible(false);
    ui->exit_btn->setVisible(false);
    m_nLoadingTimer.start();
}

void MainWindow::doActionFinished(bool success)
{
    m_nLoadingTimer.stop();
    if(success) {
        switch (m_nWinType) {
        case RUN_AS_ADMIN_FOR_CLOSE_HYPERV:
            ui->tip_label->setText(tr("The process completed successfully.\n"
                                      "Please restart your PC for the change to take effect"));
            ui->ok_btn->setVisible(true);
            ui->exit_btn->setVisible(true);
            ui->exit_btn->setText(tr("Cancel"));
            ui->icon_label->setPixmap(m_nSuccessPixmap);
            break;
        case RUN_AS_ADMIN_FOR_SETUP_HYPERV:
            ui->tip_label->setText(tr("The process completed successfully.\n"
                                      "Please restart your PC for the change to take effect"));
            ui->ok_btn->setVisible(true);
            ui->exit_btn->setVisible(true);
            ui->exit_btn->setText(tr("Cancel"));
            ui->icon_label->setPixmap(m_nSuccessPixmap);
            break;
        case RUN_AS_ADMIN_FOR_INSTALL_AEHD:
            ui->tip_label->setText(tr("Install AEHD ssuccess"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nSuccessPixmap);
            break;
        case RUN_FOR_CHECK_HYPERV:
            ui->tip_label->setText(tr("Hyper-v is closed"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nSuccessPixmap);
            break;
        case RUN_FOR_CHECK_AEHD:
            ui->tip_label->setText(tr("AEHD is running"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nSuccessPixmap);
            break;
        case RUN_FOR_HELP:
            ui->tip_label->setAlignment(Qt::AlignLeft);
            ui->tip_label->setMargin(10);
            ui->tip_label->setText("-action installHyperV check hyperv, if not running, install hyperv             \n"
                                   "-action installAEHD   close hyperv and check eahd, if not running, install aehd\n"
                                   "-action checkHyperV   check hyperv status                                      \n"
                                   "-action checkAEHD     check aehd status                                        \n");
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            break;
        default:
            break;
        }
        setExitCode(0);
    } else {
        switch (m_nWinType) {
        case RUN_AS_ADMIN_FOR_CLOSE_HYPERV:
            ui->tip_label->setText(tr("Close hyper-v fail"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nFailPixmap);
            break;
        case RUN_AS_ADMIN_FOR_SETUP_HYPERV:
            //On some Windows computers, although the installation fails,
            //but it still succeeds after restarting
            //So we do not indicate failure here, only prompt the user to restart
            ui->tip_label->setText(tr("Please restart your PC for check the effect"));
            ui->ok_btn->setVisible(true);
            ui->exit_btn->setVisible(true);
            ui->exit_btn->setText(tr("Cancel"));
            ui->icon_label->setPixmap(m_nSuccessPixmap);
            break;
        case RUN_AS_ADMIN_FOR_INSTALL_AEHD:
            ui->tip_label->setText(tr("Install AEHD fail"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nFailPixmap);
            break;
        case RUN_FOR_CHECK_HYPERV:
            ui->tip_label->setText(tr("Hyper-v is running"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nFailPixmap);
            break;
        case RUN_FOR_CHECK_AEHD:
            ui->tip_label->setText(tr("AEHD not running"));
            ui->ok_btn->setVisible(false);
            ui->exit_btn->setVisible(true);
            ui->icon_label->setPixmap(m_nFailPixmap);
            break;
        default:
            break;
        }
        setExitCode(-1);
    }
}

void MainWindow::setExitCode(int code)
{
    m_nExitCode = code;
}

int MainWindow::getExitCode()
{
    return m_nExitCode;
}

void MainWindow::showTipForInstallHyperV()
{
    ui->tip_label->setAlignment(Qt::AlignCenter);
    ui->tip_label->setText(tr("Pico emulator needs to enable Hyper-V, otherwise may cause exceptions."));
    ui->ok_btn->setVisible(true);
    ui->exit_btn->setVisible(false);
}

void MainWindow::showTipForHyperVInstalled()
{
    ui->tip_label->setAlignment(Qt::AlignCenter);
    ui->tip_label->setText(tr("Hyper-v is running"));
    ui->ok_btn->setVisible(false);
    ui->exit_btn->setVisible(true);
}

void MainWindow::showTipForHyperVUpdateWindows(const QString &tip)
{
    ui->tip_label->setAlignment(Qt::AlignCenter);
    ui->tip_label->setText(tr("Windows Hypervisor Platform not available\n "
                              "current window version is %1\n "
                              "please update to Windows 10 1803 or later").arg(tip));
    ui->ok_btn->setVisible(false);
    ui->exit_btn->setVisible(true);
}

void MainWindow::showTipForHyperVOpenBIOSVtxEnable()
{
    ui->tip_label->setAlignment(Qt::AlignCenter);
    ui->tip_label->setText(tr("Detected that CPU virtualization is not enabled, "
                              "please confirm whether virtualization is enabled in the BIOS"));
    ui->ok_btn->setVisible(false);
    ui->exit_btn->setVisible(true);
}

void MainWindow::showTipForOpenWebsite()
{
    ui->tip_label->setAlignment(Qt::AlignCenter);
    ui->tip_label->setText(tr("Automatic enable of Hyper-V failed, "
                              "please close emulator and open the website for config manually."));
    ui->ok_btn->setText(tr("open website"));
    ui->ok_btn->setVisible(true);
    ui->exit_btn->setVisible(false);
}

