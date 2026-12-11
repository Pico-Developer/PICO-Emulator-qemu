#include <QApplication>
#include <QCoreApplication>
#include <QStringList>
#include <QTranslator>
#include <iostream>

#include "pemessage-localization.h"

#include "android/skin/qt/qt-settings.h"
#include "android/skin/qt/pemessagebox.h"
#include "android/utils/debug.h"

namespace pemessage = android::emulator::pemessagebox;

int main(int argc, char* argv[]) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);

    QCoreApplication::setOrganizationName(Ui::Settings::ORG_NAME);
    QCoreApplication::setOrganizationDomain(Ui::Settings::ORG_DOMAIN);
    QCoreApplication::setApplicationName(Ui::Settings::APP_NAME);

    QApplication app(argc, argv);

    QTranslator translator;
    pemessage::installTranslator(&translator);
    if (argc < 4) {
        derror("pemessagebox needs at least 4 parameters.\n");
        return -1;
    }

    QStringList textArgs;
    for (int i = 4; i < argc; ++i) {
        textArgs.append(QString::fromUtf8(argv[i]));
    }

    const QString text = pemessage::localizedText(argv[1], textArgs);
    const QString title = pemessage::localizedText(argv[2]);
    const int index = std::stoi(argv[3]);

    PEMessageBox::Icon icon = static_cast<PEMessageBox::Icon>(index);
    PEMessageBox::AlertButtons buttons;
    PEMessageBox::AlertButton defaultButton;

    switch (icon) {
        case PEMessageBox::Information:
            buttons = PEMessageBox::AlertButtons(PEMessageBox::Cancel |
                                                 PEMessageBox::Ok);
            defaultButton = PEMessageBox::Ok;
            break;
        case PEMessageBox::NoIcon:
        case PEMessageBox::Warning:
        case PEMessageBox::Critical:
            buttons = PEMessageBox::Ok;
            defaultButton = PEMessageBox::Ok;
            break;
        case PEMessageBox::Question:
            buttons = PEMessageBox::AlertButtons(PEMessageBox::Yes |
                                                 PEMessageBox::No);
            defaultButton = PEMessageBox::Yes;
            break;
    }

    PEMessageBox w(icon, title, text, buttons);
    pemessage::localizeButtons(&w);
    w.setDefaultButton(defaultButton);
    w.show();

    QObject::connect(&app, &QApplication::aboutToQuit, [&]() {
        std::cout << "Current button ID:" << w.result();
    });

    return app.exec();
}
