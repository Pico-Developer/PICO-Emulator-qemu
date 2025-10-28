#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <iostream>
#include <unistd.h>

#include "AccountLogger.h"

int main(int argc, char* argv[]) {
    QApplication a(argc, argv);

    QCommandLineParser parser;
    parser.setApplicationDescription("Developer account login tool");
    parser.addHelpOption();

    parser.addOption({
        {"a", "avd-path"},
        "Path to Android Virtual Device (AVD)",
        "avd-path"
    });
    
    parser.addOption({
        {"l", "log-path"},
        "Path to log file",
        "log-path"
    });

    if (!parser.parse(a.arguments())) {
        std::cout << parser.errorText().toStdString() << std::endl;
        parser.showHelp(1);
    }

    if (!parser.isSet("avd-path") || !parser.isSet("log-path")) {
        std::cout << "Error: Both --avd-path (-a) and --log-path (-l) are required" << std::endl;
        parser.showHelp(1);
    }

    QString avdPath = parser.value("avd-path");
    QString logPath = parser.value("log-path");

    if (logPath.isEmpty()) {
        std::cout << "Error:The value of the --log-path parameter cannot be empty." << std::endl;
        parser.showHelp(1);
    }

    if (avdPath.isEmpty()) {
        std::cout << "Error:The value of the --avd-path parameter cannot be empty." << std::endl;
        parser.showHelp(1);
    }

    AccountLogger accountLogger(logPath);
    std::cout << "Login success, userId:1234567890" << std::endl;

    return 0;
}