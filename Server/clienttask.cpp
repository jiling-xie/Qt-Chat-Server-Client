#include "clienttask.h"
#include "mytcpsocket.h"
#include <QObject>
#include <QTcpSocket>

CLientTask::CLientTask(MyTcpSocket *socket)
{
    m_socket = socket;
}

void CLientTask::run()
{
    QObject::connect(m_socket, &QTcpSocket::readyRead, m_socket, &MyTcpSocket::receiveMsg);
    QObject::connect(m_socket, &QTcpSocket::disconnected, m_socket, &MyTcpSocket::clientOffline);
}
