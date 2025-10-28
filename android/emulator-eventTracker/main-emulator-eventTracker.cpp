#include <QCoreApplication>
#include "PicoEventTracker.h"
#include "TrackerLogger.h"
#if _WIN32
#include <windows.h>
#endif
int main(int argc, char* argv[]) {
#if _WIN32
    FreeConsole();
#endif
    QCoreApplication a(argc, argv);
    std::string version;
    bool isOverSea = false;
    bool isReleaseVersion = false;
    bool isSpaceOS = false;
    if (a.arguments().size() > 4) {
        version = a.arguments().at(1).toStdString();
        isOverSea = (a.arguments().at(2) == "1");
        isReleaseVersion = (a.arguments().at(3) == "1");
        isSpaceOS = (a.arguments().at(4) == "1");
    }
    TrackerLogger* logger  = new TrackerLogger();
    PicoEventTracker* picoEventTracker =
            new PicoEventTracker(version, nullptr, isOverSea, isReleaseVersion, isSpaceOS);
    int rv = a.exec();
    delete picoEventTracker;
    delete logger;
    return rv;
}
