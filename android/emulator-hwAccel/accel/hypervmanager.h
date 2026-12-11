#ifndef HYPERVMANAGER_H
#define HYPERVMANAGER_H

#include <QObject>
#include "cpu_accelerator.h"

class HyperVManager : public QObject
{
    Q_OBJECT
public:
    static HyperVManager* getInstance();
    bool isHyperVEnabled();
    void closeHyperV();
    bool closeHyperVFinished();

    void setupHyperV();
    bool setupHyperVFinished();

    QString getWindowsVersion();
    AndroidCpuAcceleration getCpuAcceleration();
signals:
    void sig_closeHyervFinsihed(int value);
    void sig_setupHyervFinsihed(int value);
private:
    HyperVManager(QObject* parent = nullptr);

public:
    char m_pOutputFile[2048] = {0};
};

#endif // HYPERVMANAGER_H
