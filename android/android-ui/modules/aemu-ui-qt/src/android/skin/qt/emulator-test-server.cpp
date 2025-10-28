#include "android/skin/qt/emulator-test-server.h"

#include "android/skin/qt/emulator-qt-window.h"      // for EmulatorQtWindow
#include "android/skin/qt/pico-hmd-simulator.h"      // for PicoHmdSimulator
#include "android/skin/qt/pico-ui-command-handle.h"  // for PicoUiCommandHandle

#include <QByteArray>
#include <QDataStream>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSize>
#include <QVector3D>

EmulatorTestServer::EmulatorTestServer(EmulatorQtWindow* emulatorWindow,
                                       PicoUiCommandHandle* cmdHandle)
    : m_pEmulatorWindow(emulatorWindow), m_pCmdHandle(cmdHandle) {
    m_pTcpServer = new QTcpServer(this);
    setListener();
    connect(m_pTcpServer, &QTcpServer::newConnection, this,
            &EmulatorTestServer::acceptConnection);
    connect(m_pTcpServer, &QTcpServer::acceptError, this,
            &EmulatorTestServer::on_acceptError);
}

EmulatorTestServer::~EmulatorTestServer() {
    for (int i = 0; i < m_nTcpClients.count(); i++) {
        m_nTcpClients.at(i)->close();
    }
    m_nTcpClients.clear();

    if (m_pTcpServer) {
        m_pTcpServer->close();
        delete m_pTcpServer;
    }
}

// 监听是否有客户端来访，且对任何来访者监听，端口为 20178
void EmulatorTestServer::setListener() {
    if (!m_pTcpServer->listen(QHostAddress::Any, 20178)) {
        qDebug() << m_pTcpServer->errorString();
        m_pTcpServer->close();
    } else {
        qDebug() << Q_FUNC_INFO << "listening";
    }
}

void EmulatorTestServer::acceptConnection() {
    while (m_pTcpServer->hasPendingConnections()) {
        QTcpSocket* tcpSocket = m_pTcpServer->nextPendingConnection();

        if (tcpSocket) {
            m_nTcpClients.append(tcpSocket);
        }
        connect(tcpSocket, &QTcpSocket::disconnected, this,
                &EmulatorTestServer::on_disconnected);
        connect(tcpSocket, &QTcpSocket::readyRead, this,
                &EmulatorTestServer::on_readyRead);
    }
}

void EmulatorTestServer::on_acceptError(
        QAbstractSocket::SocketError socketError) {
    qWarning() << QString("TcpServer abnormal：%1").arg(socketError);
}

void EmulatorTestServer::on_disconnected() {
    printf("on_disconnected\n");
    for (int i = 0; i < m_nTcpClients.count(); i++) {
        if (m_nTcpClients.at(i)->state() != QAbstractSocket::ConnectedState) {
            disconnect(m_nTcpClients.at(i), &QTcpSocket::disconnected, this,
                       &EmulatorTestServer::on_disconnected);
            disconnect(m_nTcpClients.at(i), &QTcpSocket::readyRead, this,
                       &EmulatorTestServer::on_readyRead);
            m_nTcpClients.takeAt(i)->deleteLater();
        }
    }
}

void EmulatorTestServer::on_readyRead() {
    for (int i = 0; i < m_nTcpClients.count(); i++) {
        if (m_nTcpClients.at(i)->bytesAvailable() <= 0) {
            return;
        }

        char data[4] = {0};
        int len = m_nTcpClients.at(i)->read(data, 4);
        if (len < 4) {
            return;
        }

        // 将网络字节序转换为本地字节序
        QByteArray networkBytes(data, 4);
        QDataStream localStream(networkBytes);
        localStream.setByteOrder(QDataStream::BigEndian);
        quint32 value = 0;
        localStream >> value;

        if (value == 1) {
            QString data = testData();
            int len = data.length();

            QByteArray sendData;
            QDataStream stream(&sendData, QIODevice::WriteOnly);

            // 设置数据流的字节顺序为大端字节序
            stream.setByteOrder(QDataStream::BigEndian);
            // 将整数写入数据流
            stream << len;

            m_nTcpClients.at(i)->write(sendData);
            m_nTcpClients.at(i)->write(data.toUtf8());
        }
    }
}

QString EmulatorTestServer::testData() {
    QVector3D pos = m_pCmdHandle->hmdSimulator()->hmdPosition();
    QVector3D forward = m_pCmdHandle->hmdSimulator()->hmdForwardVector();
    QVector3D right = m_pCmdHandle->hmdSimulator()->hmdRightVector();
    QVector3D up = m_pCmdHandle->hmdSimulator()->hmdUpVector();
    float hFov = m_pCmdHandle->hmdSimulator()->horizontalFov();
    float vFov = m_pCmdHandle->hmdSimulator()->verticalFov();

    QSize winSize = m_pEmulatorWindow->size();

    QString posStr = QString("%1,%2,%3").arg(pos.x()).arg(pos.y()).arg(pos.z());
    QString forwardStr = QString("%1,%2,%3")
                                 .arg(forward.x())
                                 .arg(forward.y())
                                 .arg(forward.z());
    QString rightStr =
            QString("%1,%2,%3").arg(right.x()).arg(right.y()).arg(right.z());
    QString upStr = QString("%1,%2,%3").arg(up.x()).arg(up.y()).arg(up.z());
    QString hFovStr = QString("%1").arg(hFov);
    QString vFovStr = QString("%1").arg(vFov);

    QJsonObject rootObj, camObj;
    camObj.insert("position", posStr);
    camObj.insert("forward", forwardStr);
    camObj.insert("right", rightStr);
    camObj.insert("up", upStr);
    camObj.insert("horizontalFov", hFovStr);
    camObj.insert("verticalFov", vFovStr);

    rootObj.insert("camera", camObj);

    QString sizeStr =
            QString("%1,%2").arg(winSize.width()).arg(winSize.height());
    rootObj.insert("window", sizeStr);

    QJsonDocument jsonDoc(rootObj);
    QString jsonString = jsonDoc.toJson(QJsonDocument::Compact);
    return jsonString;
}
