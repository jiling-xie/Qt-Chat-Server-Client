#include "mytcpserver.h"
#include "mytcpsocket.h"
#include "protocol.h"
#include "uploadtask.h"

#include <QDateTime>
#include <QDebug>

MyTcpServer& MyTcpServer::getInstance()
{
    static MyTcpServer instance;
    return instance;
}

MyTcpServer::MyTcpServer()
{
    // 每 10s 扫一次，超过 90s 没有任何数据的连接直接断开，回收 fd
    m_scanTimer = new QTimer(this);
    m_scanTimer->setInterval(10 * 1000);
    connect(m_scanTimer, &QTimer::timeout, this, &MyTcpServer::scanTimeout);
    m_scanTimer->start();
}

void MyTcpServer::incomingConnection(qintptr handle)
{
    MyTcpSocket* pTcpSocket = new MyTcpSocket;
    pTcpSocket->setSocketDescriptor(handle);
    pTcpSocket->m_lastActive = QDateTime::currentMSecsSinceEpoch();
    m_tcpSocketList.append(pTcpSocket);
    qDebug() << "新客户端连接，当前在线连接数" << m_tcpSocketList.size();
}

void MyTcpServer::removeSocket(MyTcpSocket *mySocket)
{
    if(mySocket == nullptr) return;
    m_tcpSocketList.removeOne(mySocket);
    mySocket->deleteLater();
    qDebug() << "客户端断开，剩余连接数" << m_tcpSocketList.size();
}

MyTcpSocket* MyTcpServer::findSocket(const QString &name)
{
    if(name.isEmpty()) return nullptr;
    for(MyTcpSocket* socket : m_tcpSocketList){
        if(socket->m_strLoginName == name) return socket;
    }
    return nullptr;
}

void MyTcpServer::forward(PDU *pdu, const char *caTarName)
{
    if(pdu == nullptr || caTarName == nullptr) return;
    MyTcpSocket* socket = findSocket(QString::fromUtf8(caTarName));
    if(socket == nullptr){
        qDebug() << "转发失败，对方不在线" << caTarName;
        free(pdu);
        return;
    }
    socket->write((char*)pdu, pdu->uiTotalLen);
    free(pdu);          // 转发出去的包由这里统一释放，调用方不要再使用
}

void MyTcpServer::sendTo(const QString &name, PDU *pdu)
{
    if(pdu == nullptr) return;
    MyTcpSocket* socket = findSocket(name);
    if(socket == nullptr){
        free(pdu);
        return;
    }
    socket->write((char*)pdu, pdu->uiTotalLen);
    free(pdu);
}

void MyTcpServer::scanTimeout()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<MyTcpSocket*> dead;
    for(MyTcpSocket* socket : m_tcpSocketList){
        if(now - socket->m_lastActive > HEARTBEAT_TIMEOUT_MS){
            dead.append(socket);
        }
    }
    for(MyTcpSocket* socket : dead){
        qDebug() << "心跳超时，断开连接" << socket->m_strLoginName
                 << "静默" << (now - socket->m_lastActive) << "ms";
        socket->abort();     // abort 会触发 disconnected -> clientOffline
    }
}
