/*
 * QScrollAreaWindow for custom container window layout, title bar, and
 * rounded-corner behavior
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

#pragma once

#include "qframelesshelper.h"

#include <QBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>

class QScrollAreaWindow : public QScrollArea {
    Q_OBJECT
public:
    explicit QScrollAreaWindow(QWidget* parent = nullptr);
    QScrollAreaWindow(const QString& title, QWidget* parent = nullptr);
#if defined(Q_OS_WIN)
    QScrollAreaWindow(const QString& title,
                      const QIcon& icon,
                      QWidget* parent = nullptr);
#endif
    ~QScrollAreaWindow() override = default;

    void updateWindowIcon(const QIcon& icon, const QSize& size = QSize(20, 20));
    void updateWindowTitle(const QString& text);
    void setCentralWidget(QWidget* widget);

public:
    virtual void showWindowMaximized();
    virtual void showWindowNormal();
    virtual void closeWindow();

private:
    void setSizePolicy(QWidget* w,
                       QSizePolicy::Policy h,
                       QSizePolicy::Policy v);
    QPushButton* createButton(const QString& name, const QSize& size);
    void init(const QString& title = QString(), const QIcon& icon = QIcon());
    void initWindowIcon(const QIcon& icon);
    void initWindowTitle(const QString& text);
    void initMaxMinCloseButtons();
    void setupMenuLayout();
    void setupTitleBarLayout();
    void setupMainLayout();
    void setupLayout();
    void setQtStyleSheet();
    void applyMaximizedStyle(bool maximized);
    void applyWindowCornerPreference();
    void syncMaximizedState(bool maximized);
    void requestWindowUpdate();
    void performWindowUpdate();

private slots:
    void onBtnMenuMinClicked();
    void onBtnMenuMaxClicked();
    void onBtnMenuCloseClicked();
    void onMaximizedChanged(bool);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    QSize sizeHint() const override;

private:
    QLabel* mLabelTitle = nullptr;
    QPushButton* mBtnLogo = nullptr;
    QPushButton* mBtnMenuMin = nullptr;
    QPushButton* mBtnMenuMax = nullptr;
    QPushButton* mBtnMenuClose = nullptr;

    QWidget* mWidgetMenu = nullptr;
    QWidget* mWidgetTitleBar = nullptr;
    QWidget* mWidgetMain = nullptr;
    QWidget* mWidgetCentral = nullptr;

    QFramelessHelper* mFramelessHelper = nullptr;
    QRect mWindowLastRect;
    bool mIsMaximized = false;
    bool mHasAppliedCornerPreference = false;
    bool mAppliedRoundedCorners = false;
    QTimer mUpdateCoalesceTimer;
};
