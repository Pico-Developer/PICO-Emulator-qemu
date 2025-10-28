#ifndef EMULATORTESTSERVER_H 
#define EMULATORTESTSERVER_H

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QList>
#include <QString>
class PicoUiCommandHandle;
class EmulatorQtWindow;
class EmulatorTestServer: public QObject{
public:
	EmulatorTestServer(EmulatorQtWindow* emulatorWindow, PicoUiCommandHandle* cmdHandle);
	~EmulatorTestServer();

private slots:
    void acceptConnection();
    void on_acceptError(QAbstractSocket::SocketError socketError);
    void on_disconnected();
    void on_readyRead();

private:
    void setListener();
    QString testData();

private:
    QTcpServer *m_pTcpServer = nullptr;
    QList<QTcpSocket*> m_nTcpClients;
    EmulatorQtWindow* m_pEmulatorWindow = nullptr;
    PicoUiCommandHandle* m_pCmdHandle = nullptr;
};
#endif  // PICOUICOMMANDHANDLE_H

