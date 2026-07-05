#ifndef MYTCPSERVER_H
#define MYTCPSERVER_H

#include "mytcpsocket.h"

#include <QObject>
#include <QTcpServer>
#include <QThreadPool>

class MyTcpServer : public QTcpServer
{
    Q_OBJECT
public:
    QThreadPool m_threadPool;
    QList<MyTcpSocket*> m_tcpSocketList;//用来存储连接到服务器的套接字描述符(handle)
    static MyTcpServer& getInstance();//全局访问节点
    //重写incomingConnection函数 服务器在连接客户端后会自动调用函数 但QTcpServer中函数为空 因此需要继承重写
    void incomingConnection(qintptr handle) override;
    void removeSocket(MyTcpSocket* mySocket);
    void forward(PDU* pdu,const char* caTarName);
private:
    MyTcpServer();
    MyTcpServer(const MyTcpServer& instance) = delete;
    MyTcpServer& operator=(const MyTcpServer&)=delete;
};

#endif // MYTCPSERVER_H
