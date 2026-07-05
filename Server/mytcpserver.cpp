#include "clienttask.h"
#include "mytcpserver.h"
#include "mytcpsocket.h"

MyTcpServer& MyTcpServer::getInstance()
{
    static MyTcpServer instance;
    return instance;
}

void MyTcpServer::incomingConnection(qintptr handle)
{
    qDebug() <<"新客户端连接";
    MyTcpSocket* pTcpSocket=new MyTcpSocket;
    pTcpSocket->setSocketDescriptor(handle);//设置套接字描述符
    m_tcpSocketList.append(pTcpSocket);//存入链表中
    CLientTask* task = new CLientTask(pTcpSocket);
    m_threadPool.start(task);
}

void MyTcpServer::removeSocket(MyTcpSocket *mySocket)
{
    m_tcpSocketList.removeOne(mySocket);
    mySocket->deleteLater();
    mySocket=nullptr;
    for(int i=0;i<m_tcpSocketList.size();i++) qDebug()<<m_tcpSocketList[i]->m_strLoginName;
}

void MyTcpServer::forward(PDU *pdu, const char *caTarName)
{
    if(pdu==nullptr || caTarName==nullptr) return;
    for(int i=0;i<m_tcpSocketList.size();i++)
    {
        if(m_tcpSocketList[i]->m_strLoginName==caTarName){
            m_tcpSocketList[i]->write((char*)pdu,pdu->uiTotalLen);
            qDebug() <<"forward msg pdu->uiTotalLen" <<pdu->uiTotalLen
                    <<"pdu->uiMsgLen"<<pdu->uiMsgLen
                    <<"pdu->uiType"<<pdu->uiType
                    <<"pdu->caData"<<pdu->caData
                    <<"pdu->caMsg"<<pdu->caMsg;
            break;
        }
    }
}

MyTcpServer::MyTcpServer()
{
    m_threadPool.setMaxThreadCount(8);
}
