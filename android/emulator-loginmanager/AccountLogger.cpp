#include "AccountLogger.h"
#include <iostream>

FILE* AccountLogger::mFile = nullptr;

AccountLogger::AccountLogger(const QString &logFilePath):QObject() {
    mFile = freopen(logFilePath.toStdString().c_str(), "w", stdout);
    mTimer = new QTimer(this);
    connect(mTimer, &QTimer::timeout, this, &AccountLogger::flushStdout);
    mTimer->setInterval(500);
    mTimer->start();
}

AccountLogger::~AccountLogger() {
    if (mFile != nullptr) {
        flushStdout();
        fclose(mFile);
        mFile = nullptr;
    }

    mTimer->stop();
    delete mTimer;
    mTimer = nullptr;
}

void AccountLogger::flushStdout() {
    fflush(stdout);
}

