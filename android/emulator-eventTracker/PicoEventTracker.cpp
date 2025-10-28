#include "PicoEventTracker.h"
#include "TrackerLogger.h"

#include "aemu/base/files/PathUtils.h"
#include "aemu/base/sockets/SocketUtils.h"
#include "android/base/system/System.h"
#include "android/utils/path.h"

#include <QDataStream>
#include <QDateTime>
#include <QFile>
#include <cinttypes>
#include <iostream>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#endif

using android::base::System;

static constexpr int kDeviceIdMsg = 888;

static const QHash<int, QString> EVENT_HASH = {
        {0, "ui_button"},
};

static bool getEventType = false;
static bool getMsglen = false;
static bool getMsgOk = false;

static int eventType = -1;
static int msgLen = -1;
static char buffer[4096] = {0};
static char* buf = buffer;

PicoEventTracker::PicoEventTracker(const std::string& version,
                                   QObject* parent,
                                   bool isOverSea,
                                   bool isReleaseVersion,
                                   bool isSpaceOS)
    : QObject(parent),
      mVersion(version),
      m_nIsOverSea(isOverSea),
      m_nIsRelease(isReleaseVersion),
      m_nIsSpaceOS(isSpaceOS),
      mTcpSocketClient(new QTcpSocket) {
    std::cout << "PicoEventTracker::PicoEventTracker "
              << "version: " << mVersion << " isoversea: " << m_nIsOverSea
              << " isRelease: " << m_nIsRelease << "isSpaceOS" << m_nIsSpaceOS
              << std::endl;

    connect(mTcpSocketClient.get(), &QTcpSocket::connected, this,
            &PicoEventTracker::onConnected);
    connect(mTcpSocketClient.get(), &QTcpSocket::readyRead, this,
            &PicoEventTracker::processTrackingEvent);
    connect(mTcpSocketClient.get(), &QTcpSocket::disconnected, this,
            &PicoEventTracker::onDisconnected);

    m_pKeepAliveTimer = new QTimer(this);
    m_pKeepAliveTimer->setInterval(10000);
    connect(m_pKeepAliveTimer, &QTimer::timeout, this,
            &PicoEventTracker::slot_keepAliveTimer);
    startTracker();
}

PicoEventTracker::~PicoEventTracker() {
    std::cout << "PicoEventTracker: ~PicoEventTracker! " << std::endl;
    disconnect(mTcpSocketClient.get(), nullptr, nullptr, nullptr);
    m_pKeepAliveTimer->stop();
    endTracker();
}

void PicoEventTracker::startTracker() {
    std::cout << ": PicoEventTracker: startTracker!" << std::endl;

    // init socket
    mTcpSocketClient->abort();
    mTcpSocketClient->connectToHost("127.0.0.1", 20179);
    m_pKeepAliveTimer->start();
    std::cout << "PicoEventTracker: connect to Host!" << std::endl;
}

void PicoEventTracker::endTracker() {
    std::cout << "PicoEventTracker: end Tracker!" << std::endl;
    System::get()->sleepMs(3000);

    if (mTcpSocketClient->state() == QAbstractSocket::ConnectedState) {
        mTcpSocketClient->close();
    }
    std::cout << "PicoEventTracker::endTracker  end" << std::endl;
    fflush(stdout);
}

void PicoEventTracker::processTrackingEvent() {
    m_nServiceExit = false;
    if (getEventType == false) {
        int len1 = mTcpSocketClient->read((char*)(&eventType), sizeof(int));
        if (len1 < 4) {
            std::cerr << "PicoEventTracker::processTrackingEvent Failed to"
                      << "getEventType: len = " << len1 << " return"
                      << std::endl;
            return;
        }
        eventType = ntohl(eventType);
        getEventType = true;
    }

    if (getMsglen == false) {
        int len2 = mTcpSocketClient->read((char*)(&msgLen), sizeof(int));
        if (len2 < 4) {
            std::cerr << "PicoEventTracker::processTrackingEventFailed to "
                         "getMsglen: "
                      << len2 << " return " << std::endl;
            return;
        }
        msgLen = ntohl(msgLen);
        getMsglen = true;
    }

    if (getMsgOk == false) {
        while (msgLen > 0) {
            qint64 ret = mTcpSocketClient->read(buf, msgLen);
            if (ret <= 0) {
                std::cerr << "Failed to getMsg: ret " << ret << " return "
                          << std::endl;
                return;
            }
            buf = buf + ret;
            msgLen -= ret;
        }
        getMsgOk = true;
    }

    if (getMsgOk) {
        if (EVENT_HASH.contains(eventType)) {
            QString eventQStr = EVENT_HASH.value(eventType);
            std::string tmpStr = eventQStr.toStdString();
            const char* eventCStr = tmpStr.c_str();
            std::cout << "applog: event:" << eventCStr << " json:" << buffer
                      << std::endl;
        } else if (eventType == 1000) {
            std::cout << "getMeg:event type is 1000, mean upload log:" << buffer
                      << " to slardar" << std::endl;
        }

        getEventType = false;
        getMsglen = false;
        getMsgOk = false;

        eventType = -1;
        msgLen = -1;
        memset(buffer, 0, 4096);
        buf = buffer;
    }
}

void PicoEventTracker::onConnected() {
    QString tm = QDateTime::currentDateTime().toString("hh:mm:ss.zzz");
    std::cout << tm.toStdString() << ": PicoEventTracker: Server connected"
              << std::endl;
    if (mTcpSocketClient &&
        mTcpSocketClient->state() == QAbstractSocket::ConnectedState) {
        std::string deviceId = "0EGGB089999C";
        char data[256] = {0};
        uint32_t nEventType = htonl(kDeviceIdMsg);
        uint32_t nLen = htonl(deviceId.size());
        memcpy(data, (void*)(&nEventType), sizeof(nEventType));
        memcpy(data + sizeof(nEventType), (void*)(&nLen), sizeof(nLen));
        memcpy(data + sizeof(nEventType) + sizeof(nLen), deviceId.c_str(), deviceId.size());
        bool rv = android::base::socketSendAll(
                mTcpSocketClient->socketDescriptor(), data,
                sizeof(nEventType) + sizeof(nLen) + deviceId.size());
        if (rv == false) {
            std::cerr << "PicoEventTracker: Failed to send data to server: rv "
                         "== false"
                      << std::endl;
        } else {
            std::cout << "PicoEventTracker: send data to server: " << deviceId
                      << std::endl;
        }
    }
    if (!mTcpSocketClient->waitForBytesWritten()) {
        std::cerr << "PicoEventTracker: Failed to send data to server: "
                  << mTcpSocketClient->errorString().toStdString() << std::endl;
    }
}

void PicoEventTracker::onDisconnected() {
    std::cout << "PicoEventTracker: Server disconnected" << std::endl;
    QCoreApplication::quit();
}

void PicoEventTracker::slot_keepAliveTimer() {
    if (m_nServiceExit == true) {
        // 10s not receive data, mean server exit,client quit
        std::cout << "slot keep Alive Timer invoke quit" << std::endl;
        QCoreApplication::quit();
    } else {
        m_nServiceExit = true;
    }
}