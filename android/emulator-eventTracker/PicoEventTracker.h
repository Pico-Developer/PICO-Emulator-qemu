#ifndef PICOEVENTTRACKER_H
#define PICOEVENTTRACKER_H

#include <QCoreApplication>
#include <QScopedPointer>  // for QScopedPointer
#include <QTcpSocket>      // for QTcpSocket
#include <QTimer>
#include <QString>
#include <QFutureWatcher>

#include <string>

class PicoEventTracker : public QObject {
    Q_OBJECT
public:
    PicoEventTracker(const std::string& version,
                     QObject* parent = nullptr,
                     bool isOverSea = false,
                     bool isReleaseVersion = false,
                     bool isSpaceOS = false);
    ~PicoEventTracker();

    void startTracker();
    void endTracker();

public slots:
    void processTrackingEvent();
    void onConnected();
    void onDisconnected();
    void slot_keepAliveTimer();

private:
    QScopedPointer<QTcpSocket> mTcpSocketClient;
    int64_t startTime = 0;
    QTimer* m_pKeepAliveTimer = nullptr;
    bool m_nServiceExit = false;
    std::string mVersion;
    bool m_nIsOverSea = false;
    bool m_nIsRelease = false;
    bool m_nIsSpaceOS = false;
};
#endif
