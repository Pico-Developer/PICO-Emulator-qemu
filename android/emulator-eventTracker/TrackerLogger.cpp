#include "TrackerLogger.h"
#include "aemu/base/files/PathUtils.h"
#include "android/base/system/System.h"
#include "android/utils/path.h"

#include <iostream>

using android::base::PathUtils;
using android::base::System;
const constexpr char kLogDir[] = "tracker-log";
const constexpr char kFileName[] = "tracker.log";

FILE* TrackerLogger::mFile;

TrackerLogger::TrackerLogger():QObject() {
    if (mFile == nullptr) {
        auto path = getDefaultDir();
        //a+
        mFile = freopen(path.c_str(), "a+", stdout);//fopen(path.c_str(), "w");
    }

    mTimer = new QTimer(this);
    connect(mTimer, &QTimer::timeout, this, &TrackerLogger::flushStdout);
    mTimer->setInterval(2000);
    mTimer->start();
}

TrackerLogger::~TrackerLogger() {
    if (mFile != nullptr) {
        fclose(mFile);
        mFile = nullptr;
    }

    mTimer->stop();
    delete mTimer;
    mTimer = nullptr;
}

void TrackerLogger::flushStdout() {
    fflush(stdout);
}

std::string TrackerLogger::getDefaultDir() {
    int success = 0;
    std::string trackerLogDir =
            ::android::base::pj(System::get()->getTempDir(), kLogDir);
    if (!path_exists(trackerLogDir.c_str())) {
        success = path_mkdir_if_needed(trackerLogDir.c_str(), 0777);
    }
    if (success != 0) {
        std::cerr << "create tracker-log dir fail" << std::endl;
        return std::string();
    }

    auto dir = ::android::base::pj(trackerLogDir, kFileName);
    std::cout << "TrackerLog dir is: " << dir << std::endl;
    return dir;
}
