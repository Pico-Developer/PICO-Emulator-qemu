#pragma once

#include "qframelesshelper.h"

#include <QBoxLayout>
#include <QLabel>
#include <QIcon>
#include <QPushButton>
#include <QScrollArea>

class QScrollAreaWindow : public QScrollArea
{
    Q_OBJECT
public:
    explicit QScrollAreaWindow(QWidget *parent = nullptr);
    QScrollAreaWindow(const QString &title, QWidget *parent = nullptr);
#if defined(Q_OS_WIN)
    QScrollAreaWindow(const QString &title, const QIcon &icon, QWidget *parent = nullptr);
#endif
    ~QScrollAreaWindow();

    void updateWindowIcon(const QIcon &icon, const QSize &size = QSize(20, 20));
    void updateWindowTitle(const QString &text);
    void setCentralWidget(QWidget *widget);

public:
    virtual void showWindowMaximized();
    virtual void showWindowNormal();

private:
    void setSizePolicy(QWidget *w, QSizePolicy::Policy h, QSizePolicy::Policy v);
    QPushButton *createButton(const QString &name, const QSize &size);
    void init(const QString &title = QString(), const QIcon &icon = QIcon());
    void initWindowIcon(const QIcon &icon);
    void initWindowTitle(const QString &text);
    void initMaxMinCloseButtons();
    void setupMenuLayout();
    void setupTitleBarLayout();
    void setupMainLayout();
    void setupLayout();
    void setQtStyleSheet();

private slots:
    void onBtnMenuMinClicked();
    void onBtnMenuMaxClicked();
    void onBtnMenuCloseClicked();
    void onMaximizedChanged(bool);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    QSize sizeHint() const override;

public:
    QLabel *mLabelTitle = nullptr;
    QPushButton *mBtnLogo = nullptr;
    QPushButton *mBtnMenuMin = nullptr;
    QPushButton *mBtnMenuMax = nullptr;
    QPushButton *mBtnMenuClose = nullptr;

    QWidget *mWidgetMenu = nullptr;
    QWidget *mWidgetTitleBar = nullptr;
    QWidget *mWidgetMain = nullptr;
    QWidget *mWidgetCentral = nullptr;

    QFramelessHelper *mFramelessHelper = nullptr;
    QRect mWindowLastRect = geometry();
};
