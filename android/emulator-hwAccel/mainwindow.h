#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QFrame>
#include <QTimer>
#include <QPixmap>

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class MainWindow : public QFrame
{
    Q_OBJECT

public:
    enum WINDOW_TYPE {
        RUN_AS_UNKOWN = 0,
        RUN_AS_ADMIN_FAIL_FOR_CLOSE_HYPERV,
        RUN_AS_ADMIN_FAIL_FOR_SETUP_HYPERV,
        RUN_AS_ADMIN_FAIL_FOR_INSTALL_AEHD,
        RUN_AS_ADMIN_FOR_CLOSE_HYPERV,
        RUN_AS_ADMIN_FOR_SETUP_HYPERV,
        RUN_AS_ADMIN_FOR_INSTALL_AEHD,
        RUN_FOR_CHECK_HYPERV,
        RUN_FOR_CHECK_AEHD,
        RUN_FOR_HELP,
        RUN_FOR_TIP_HYPERV_INSTALLED,
        RUN_FOR_TIP_INSTALL_HYPERV,
        RUN_FOR_TIP_OPEN_WEBSITE
    };

    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    void setWindowType(WINDOW_TYPE type);
    void runAsAdminFail();
    void beginDoAction();
    void doActionFinished(bool success);
    void setExitCode(int code);
    int getExitCode();
    void showTipForInstallHyperV();
    void showTipForHyperVInstalled();
    void showTipForHyperVUpdateWindows(const QString& tip);
    void showTipForHyperVOpenBIOSVtxEnable();
    void showTipForOpenWebsite();

signals:
    void requestHyperVOk();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void onBtnCloseClicked();
    void onOkBtnClicked();
    void onExitBtnClicked();
    void onRotateImage();

private:
    Ui::MainWindow *ui;
    bool mIsMousePressed;
    QPointF mMousePoint;
    QTimer m_nLoadingTimer;
    QPixmap m_nLoadingPixmap;
    QPixmap m_nFailPixmap;
    QPixmap m_nSuccessPixmap;

    int m_nExitCode = 0;
    WINDOW_TYPE m_nWinType = RUN_AS_UNKOWN;
};
#endif // MAINWINDOW_H
