#include "mytcpserver.h"
#include "server.h"

#include <QFile>
#include <QDebug>

Server::Server(QWidget *parent)
    : QWidget(parent)
{
    loadConfig();
    MyTcpServer::getInstance().listen(QHostAddress(m_strIP),m_usPort);//监听
}

Server::~Server()
{
}

void Server::loadConfig()
{
    QFile file(":/socket.config");
    if(!file.open(QIODevice::ReadOnly)) {
        qDebug() <<"loadConfig 文件打开失败" ;
        return ;
    }
    QString strData = QString(file.readAll());
    QStringList strList = strData.split("\r\n");
    m_strIP=strList[0];
    m_usPort=strList[1].toUShort();
    m_rootPath=strList[2];
    qDebug() <<"m_strIP" <<m_strIP
            <<"m_usPort" <<m_usPort
            <<"m_rootPath" <<m_rootPath;
    file.close();
}

Server &Server::getInstance()
{
    static Server instance;
    return instance;
}

