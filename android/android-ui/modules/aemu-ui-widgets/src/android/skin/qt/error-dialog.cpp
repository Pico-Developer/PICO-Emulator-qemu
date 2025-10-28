// Copyright (C) 2015 The Android Open Source Project
//
// This software is licensed under the terms of the GNU General Public
// License version 2, as published by the Free Software Foundation, and
// may be copied, distributed, and modified under those terms.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.

#include "android/skin/qt/error-dialog.h"

#include "aemu/base/memory/OnDemand.h"  // for OnDemand
#include "android/skin/qt/pemessagebox.h"
#include "android/utils/debug.h"

using Dialog = android::base::AtomicMemberOnDemandT<PEMessageBox,
                                                    PEMessageBox::Icon,
                                                    QString,
                                                    QString,
                                                    PEMessageBox::AlertButton,
                                                    QWidget*>;

static Dialog* sErrorDialog = nullptr;

void initErrorDialog(QWidget* parent, bool qt_hide_window) {
    // This dialog will be deleted when the parent is deleted, which occurs
    // when the emulator closes.
    if (!sErrorDialog && !qt_hide_window) {
        sErrorDialog = new Dialog(PEMessageBox::Warning, "Warning", "",
                                  PEMessageBox::Ok, parent);
    }
}

void showErrorDialog(const QString& message, const QString& title) {
    // b/194152586 Showing error dialog in embedded mode caused
    // emulator to crash. To workaround, print to terminal instead
    // when running as embedded emulator.
    if (sErrorDialog) {
        sErrorDialog->get().setModal(true);
        sErrorDialog->get().setText(message);
        sErrorDialog->get().setTitle(title);
        sErrorDialog->get().exec();
    } else {
         derror("%s : %s", title.toStdString(), message.toStdString());
    }
}

void deleteErrorDialog() {
    delete sErrorDialog;
    sErrorDialog = nullptr;
}

static Dialog* sSettingErrorDialog = nullptr;

void initSettingErrorDialog(QWidget* parent, bool qt_hide_window) {
    if (!sSettingErrorDialog && !qt_hide_window) {
        sSettingErrorDialog = new Dialog(PEMessageBox::Warning, "Warning", "",
                                         PEMessageBox::Ok, parent);
    }
}

void showSettingErrorDialog(const QString& message, const QString& title) {
    if (sSettingErrorDialog) {
        sSettingErrorDialog->get().setModal(true);
        sSettingErrorDialog->get().setText(message);
        sSettingErrorDialog->get().setTitle(title);
        sSettingErrorDialog->get().exec();
    } else {
        derror("%s : %s", title.toStdString().c_str(),
               message.toStdString().c_str());
    }
}

void deleteSettingErrorDialog() {
    delete sSettingErrorDialog;
    sSettingErrorDialog = nullptr;
}