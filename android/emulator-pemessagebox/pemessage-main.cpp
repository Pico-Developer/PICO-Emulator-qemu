#include <QApplication>
#include <iostream>

#include "android/skin/qt/pemessagebox.h"
#include "android/utils/debug.h"

int main(int argc, char* argv[]) {
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);

    QApplication app(argc, argv);
    if (argc != 4) {
        derror("pemessagebox needs 4 parameters.\n");
        return -1;
    }

    const char* text = argv[1];
    const char* title = argv[2];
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
    w.setDefaultButton(defaultButton);
    w.show();

    QObject::connect(&app, &QApplication::aboutToQuit, [&]() {
        std::cout << "Current button ID:" << w.result();
    });

    return app.exec();
}
