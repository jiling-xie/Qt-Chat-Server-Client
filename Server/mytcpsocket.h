#ifndef MYTCPSOCKET_H
#define MYTCPSOCKET_H

#include "reshandle.h"
#include "protocol.h"

#include <QObject>
#include <qtcpsocket.h>

class MyTcpSocket: public QTcpSocket
{
    Q_OBJECT
public:
    QString m_strLoginName;
    ResHandle* m_handleMsg;
    QByteArray buff;
    MyTcpSocket();
    ~MyTcpSocket();
    void sendMsg(PDU* respdu);//封装发送消息的函数
    PDU* readMsg();
    PDU* handleMsg(PDU* pdu);
public slots:
    void receiveMsg();//槽函数
    void clientOffline();
};

#endif // MYTCPSOCKET_H
