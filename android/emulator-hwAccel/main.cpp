#include "mainwindow.h"
#include <Windows.h>
#include <QApplication>
#include <QByteArray>
#include <QTranslator>
#include <QSettings>
#include <QStandardPaths>
#include <QDir>
#include <QMutex>
#include <QSharedMemory>
#include <QMessageBox>

#include "win32utils.h"
#include "logger.h"
#include "hypervmanager.h"
#include "aehdmanager.h"

#if defined(_WIN32)
int main(int argc, char *argv[]);

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return main(__argc, __argv);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    return main(__argc, __argv);
}
#endif

//log   C:\Users\Admin\AppData\Local\Temp\hypervOutput.txt
//log   C:\Users\Admin\AppData\Local\Temp\aehdOutput.txt

//isAdmin : when run this function, app already is admin.
static int doInstallAEHD(MainWindow* win, bool afterCloseHyperV = false) {
    dprint("enter do install aehd, after close hyperv:%d", afterCloseHyperV ? 1 : 0);
    std::pair<int, std::string> result = AEHDManager::getInstance()->doAEHDAction(AEHDManager::ACTION_CHECK);
    if(result.first == 4) {
        dprint("do InstallAEHD aehd is running, can run emulator, exit\n");
        if(afterCloseHyperV == true) {
            //Will not execute terminal logic unless an error occurs
            win->setWindowType(MainWindow::RUN_AS_ADMIN_FOR_CLOSE_HYPERV);
            win->doActionFinished(true);
            return 0;
        } else {
            win->setWindowType(MainWindow::RUN_AS_ADMIN_FOR_INSTALL_AEHD);
            win->doActionFinished(true);
            win->show();
            qApp->exec();
            return win->getExitCode();
        }
    }

    //-1: run as admin fail;
    //0: no action
    //1: run as admin success
    int runAsAdmin = 0;
    if(afterCloseHyperV == false && Win32Utils::isRunAsAdmin() == false) {
        dprint("do install aehd: run as admin with params -action installAEHD");
        bool rv =  Win32Utils::startAsAdmin("-action installAEHD");
        runAsAdmin = rv ? 1 : -1;
    }

    if(runAsAdmin == 1) {
        dprint("do InstallAEHD for install aehd, start as admin success, exit 0\n");
        return 0;
    }

    if(runAsAdmin == -1) {
        dprint("do InstallAEHD run as admin fail");
        win->setWindowType(MainWindow::RUN_AS_ADMIN_FAIL_FOR_INSTALL_AEHD);
        win->runAsAdminFail();
        win->show();
        qApp->exec();
        return win->getExitCode();
    }

    if(runAsAdmin == 0) {
        if(afterCloseHyperV == false) {
            win->setWindowType(MainWindow::RUN_AS_ADMIN_FOR_INSTALL_AEHD);
        } else {
            win->setWindowType(MainWindow::RUN_AS_ADMIN_FOR_CLOSE_HYPERV);
        }
        std::pair<int, std::string> result =
                AEHDManager::getInstance()->doAEHDAction(AEHDManager::ACTION_INSTALL);
        if(result.first == 4) {
            dprint("do InstallAEHD install aehd success");
            win->doActionFinished(true);

        } else {
            dprint("do InstallAEHD install aehd fail");
            if(afterCloseHyperV == false) {
                win->doActionFinished(false);
            } else {
                win->doActionFinished(true);
            }
        }

        if(afterCloseHyperV == false) {
            win->show();
            qApp->exec();
            return win->getExitCode();
        } else {
            return result.first == 4;
        }
    }
    return 0;
}

static int doCloseHyperV(MainWindow* win) {
    dprint("enter do close hyperv");
    if(HyperVManager::getInstance()->isHyperVEnabled() == false) {
        dprint("do close hyperv: hyperv is closed, invoke do install aehd");
        doInstallAEHD(win, false);
        return 0;
    }

    //-1: run as admin fail;
    //0: no action
    //1: run as admin success
    int runAsAdmin = 0;
    if(Win32Utils::isRunAsAdmin() == false) {
        dprint("do close hyperv: run as admin with params -action installaehd");
        bool rv =  Win32Utils::startAsAdmin("-action installaehd");
        runAsAdmin = rv ? 1 : -1;
    }

    if(runAsAdmin == 1) {
        dprint("do close hyperv: for close hyperv, start as admin success, exit 0\n");
        return 0;
    }

    if(runAsAdmin == -1) {
        dprint("do close hyperv: run ad admin fail");
        win->setWindowType(MainWindow::RUN_AS_ADMIN_FAIL_FOR_CLOSE_HYPERV);
        win->runAsAdminFail();
        win->show();
        qApp->exec();
        return win->getExitCode();
    }

    if(runAsAdmin == 0) {
        dprint("do close hyperv: run as admin to begin close hyperv");
        win->setWindowType(MainWindow::RUN_AS_ADMIN_FOR_CLOSE_HYPERV);
        win->beginDoAction();
        win->show();
        HyperVManager::getInstance()->closeHyperV();
        QObject::connect(HyperVManager::getInstance(), &HyperVManager::sig_closeHyervFinsihed, win, [win](int value){
            dprint("sig close hyperv finished, invoke do install aehd");
            doInstallAEHD(win, true);
        });
        qApp->exec();
        return win->getExitCode();
    }
    return 0;
}

static int doSetupHyperV(MainWindow* win) {
    dprint("enter do setup hyperv =================");
    bool whpxEnabled = HyperVManager::getInstance()->isHyperVEnabled();
    AndroidCpuAcceleration status = HyperVManager::getInstance()->getCpuAcceleration();
    dprint("do setup hyperv whpxEnabled is:%d, cpuAcceleration is:%d\n", whpxEnabled, status);
    if(whpxEnabled) {
        dprint("do setup hyperv: hyperv is running, return");
        win->setWindowType(MainWindow::RUN_FOR_TIP_HYPERV_INSTALLED);
        win->showTipForHyperVInstalled();
        win->show();
        qApp->exec();
        return 0;
    }

    if(status == ANDROID_CPU_ACCELERATION_WINDOWS_LOW) {
        //need tip user to update windows version
        QString version = HyperVManager::getInstance()->getWindowsVersion();
        win->setWindowType(MainWindow::RUN_FOR_TIP_HYPERV_INSTALLED);
        win->showTipForHyperVUpdateWindows(version);
        win->show();
        qApp->exec();
        return 0;
    }

    if(status == ANDROID_CPU_ACCELERATION_NO_CPU_SUPPORT ||
        status == ANDROID_CPU_ACCELERATION_BIOS_VTX_DISABLE) {
        //need tip user to update windows version
        QString version = HyperVManager::getInstance()->getWindowsVersion();
        win->setWindowType(MainWindow::RUN_FOR_TIP_HYPERV_INSTALLED);
        win->showTipForHyperVOpenBIOSVtxEnable();
        win->show();
        qApp->exec();
        return 0;
    }

    //-1: run as admin fail;
    //0: Now it's admin
    //1: run as admin success
    int runAsAdmin = 0;
    if(Win32Utils::isRunAsAdmin() == false) {
        dprint("do setup hyperv: run as admin with params -action installHyperV");
        bool rv =  Win32Utils::startAsAdmin("-action installHyperV");
        runAsAdmin = rv ? 1 : -1;
    }

    if(runAsAdmin == 1) {
        dprint("do setup hyperv: for setup hyperv, start as admin success, exit 0\n");
        return 0;
    }

    if(runAsAdmin == -1) {
        dprint("do setup hyperv: run ad admin fail");
        win->setWindowType(MainWindow::RUN_AS_ADMIN_FAIL_FOR_SETUP_HYPERV);
        win->runAsAdminFail();
        win->show();
        qApp->exec();
        return win->getExitCode();
    }

    if(runAsAdmin == 0) {
        dprint("do setup hyperv: run as admin to begin setup hyperv");
        win->setWindowType(MainWindow::RUN_AS_ADMIN_FOR_SETUP_HYPERV);
        win->beginDoAction();
        win->show();
        HyperVManager::getInstance()->setupHyperV();
        QObject::connect(HyperVManager::getInstance(), &HyperVManager::sig_setupHyervFinsihed, win, [win](int value){
            dprint("sig setup hyperv finished, will prompt the user to restart the computer.");
            win->doActionFinished(value == 1 ? true : false);
        });
        qApp->exec();
        return win->getExitCode();
    }
    return 0;
}

int main(int argc, char *argv[]) {

    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling, true);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps, true);
    QApplication a(argc, argv);
    QLocale locale = QLocale::system();
    if(locale.language() == QLocale::Chinese) {
        QTranslator *translator = new QTranslator(&a);
        if(translator->load(":/translations/translations/zh_CN.qm")){
            a.installTranslator(translator);
        } else {
            dprint("Error loading source localization ");
        }
    }

    //保证程序单例运行
    // 创建 QSharedMemory 对象
//    QSharedMemory sharedMemory("hwAccelSetupIdentifier");
//    // 尝试获取 shared memory
//    if (!sharedMemory.create(1)) {
//        // 如果创建失败，表示已经有另一个实例在运行
//        QMessageBox::warning(nullptr, "Warning", QObject::tr("Another hwAccelSetup is already running."));
//        return 0; // 退出程序
//    }

    auto parsecmd = [&a]() {
        QStringList args = a.arguments();
        if(args.size() > 1) {
            if(args.at(1) == "--help") {
                return args.at(1);
            } else if(args.size() > 2 && args.at(1) == "-action") {
                return args.at(2);
            }
        }
        return QString();
    };

    QString action = parsecmd();
    std::string parm = action.toStdString();
    dprint("action ================ is:%s\n", parm.c_str());

    MainWindow w;
    if(action == "--help") {
        w.setWindowType(MainWindow::RUN_FOR_HELP);
        dprint("-action installHyperV \tcheck hyperv, if not running, install hyperv           \n"
               "-action installAEHD \tclose hyperv and check eahd, if not running, install aehd\n"
               "-action checkHyperV \tcheck hyperv status                                      \n"
               "-action checkAEHD \tcheck aehd status                                          \n");
        w.doActionFinished(true);
        w.show();
        a.exec();
        return w.getExitCode();
    }

    if(action.toLower() == "requesthyper-v" ||
            action.toLower() == "requesthyperv") {
        dprint("enter do tip install hyperv-----------");
        MainWindow w;
        w.setWindowType(MainWindow::RUN_FOR_TIP_INSTALL_HYPERV);
        w.showTipForInstallHyperV();
        QObject::connect(&w, &MainWindow::requestHyperVOk, &w, [&w, &a](){
            bool rv =  Win32Utils::startAsAdmin("-action installHyperV");
            if(!rv) {
                dprint("do tip install hyperv: run as admin fail");
                w.setWindowType(MainWindow::RUN_AS_ADMIN_FAIL_FOR_SETUP_HYPERV);
                w.runAsAdminFail();
            } else {
                dprint("do tip install hyperv: run as admin success, exit");
                a.quit();
            }
        });
        w.show();
        a.exec();
        return 0;
    }

    if(action.toLower() == "openwebsite") {
        dprint("enter do tip open website-----------");
        MainWindow w;
        w.setWindowType(MainWindow::RUN_FOR_TIP_OPEN_WEBSITE);
        w.showTipForOpenWebsite();
        w.show();
        a.exec();
        return 0;
    }

    if(action.isEmpty() || action.toLower() == "installhyperv" ||
            action.toLower() == "installhyper-v") {
        int rv = doSetupHyperV(&w);
        return rv;
    }

    if(action.toLower() == "installaehd") {
        int rv = doCloseHyperV(&w);
        return rv;
    }

    if(action.toLower() == "checkhyperv" || action.toLower() == "checkhyper-v") {
        dprint("actin is check hyperv");
        w.setWindowType(MainWindow::RUN_FOR_CHECK_HYPERV);
        bool whpxEnabled = HyperVManager::getInstance()->isHyperVEnabled();
        if(whpxEnabled) {
            dprint("win main whpx is enabled\n");
        } else {
            dprint("win main whpx is disabled\n");
        }
        w.doActionFinished(!whpxEnabled);
        w.show();
        a.exec();
        return w.getExitCode();
    }

    if(action.toLower() == "checkaehd") {
        w.setWindowType(MainWindow::RUN_FOR_CHECK_AEHD);
        std::pair<int, std::string> result =
                AEHDManager::getInstance()->doAEHDAction(AEHDManager::ACTION_CHECK);
        bool running = false;
        if(result.first == 4) {
            running = true;
            dprint("win main aehd is running");
        } else {
            running = false;
            dprint("win main aehd not running");
        }
        w.doActionFinished(running);
        w.show();
        a.exec();
        return w.getExitCode();
    }
    dprint("unkown action, please run --help\n");
    return 0;
}
