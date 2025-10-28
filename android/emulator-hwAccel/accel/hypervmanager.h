#ifndef HYPERVMANAGER_H
#define HYPERVMANAGER_H

#include <QObject>
class HyperVManager : public QObject
{
    Q_OBJECT
public:
    static HyperVManager* getInstance();
    bool isHyperVClosed();
    bool isWHPXEnabled(std::string& tip);
    void closeHyperV();
    bool closeHyperVFinished();

    void setupHyperV();
    bool setupHyperVFinished();
signals:
    void sig_closeHyervFinsihed(int value);
    void sig_setupHyervFinsihed(int value);
private:
    HyperVManager(QObject* parent = nullptr);

public:
    char m_pOutputFile[2048] = {0};
};

#endif // HYPERVMANAGER_H
