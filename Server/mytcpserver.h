#ifndef MYTCPSERVER_H
#define MYTCPSERVER_H

#include "mytcpsocket.h"
#include "protocol.h"

#include <QObject>
#include <QTcpServer>
#include <QTimer>

class MyTcpServer : public QTcpServer
{
    Q_OBJECT
public:
    QList<MyTcpSocket*> m_tcpSocketList;    // 在线连接表
    static MyTcpServer& getInstance();      // 全局访问节点

    // 重写 incomingConnection：新连接直接在服务器线程里托管
    void incomingConnection(qintptr handle) override;
    void removeSocket(MyTcpSocket* mySocket);
    MyTcpSocket* findSocket(const QString& name);
    void forward(PDU* pdu, const char* caTarName);
    void sendTo(const QString& name, PDU* pdu);   // 接管 pdu 所有权，找不到人就直接释放

private:
    MyTcpServer();
    MyTcpServer(const MyTcpServer& instance) = delete;
    MyTcpServer& operator=(const MyTcpServer&)=delete;

    void scanTimeout();          // 定期清理心跳超时的连接
    QTimer* m_scanTimer = nullptr;
};

#endif // MYTCPSERVER_H
