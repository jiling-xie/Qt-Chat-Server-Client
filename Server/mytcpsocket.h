#ifndef MYTCPSOCKET_H
#define MYTCPSOCKET_H

#include "reshandle.h"
#include "protocol.h"

#include <QObject>
#include <QTcpSocket>

class MyTcpSocket: public QTcpSocket
{
    Q_OBJECT
public:
    QString m_strLoginName;
    ResHandle* m_handleMsg = nullptr;
    QByteArray buff;
    qint64 m_lastActive = 0;      // 最后一次收到数据的时间（心跳超时判定）

    MyTcpSocket();
    ~MyTcpSocket();

    void sendMsg(PDU* respdu);    // 发送并释放 PDU
    PDU* readMsg();
    PDU* handleMsg(PDU* pdu);

public slots:
    void receiveMsg();
    void clientOffline();
};

#endif // MYTCPSOCKET_H
