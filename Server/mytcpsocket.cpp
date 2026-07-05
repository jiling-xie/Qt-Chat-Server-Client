#include "mytcpsocket.h"
#include "mytcpserver.h"
#include "operatedb.h"
#include "protocol.h"


MyTcpSocket::MyTcpSocket()
{
    connect(this,&QTcpSocket::readyRead,this,&MyTcpSocket::receiveMsg);//关联socket和槽函数
    connect(this,&QTcpSocket::disconnected,this,&MyTcpSocket::clientOffline);//关联下线信号和槽函数
    m_handleMsg=new ResHandle;
}

MyTcpSocket::~MyTcpSocket()
{
    delete m_handleMsg;
}

void MyTcpSocket::sendMsg(PDU *respdu)
{
    if(respdu==nullptr)
    {
        qDebug() <<"respdu==NULL";
        return;
    }
    qDebug() <<"respdu"<<respdu;
    this->write((char*)respdu,respdu->uiTotalLen);
    qDebug() <<"sendmsg send msg respdu->uiTotalLen" <<respdu->uiTotalLen
            <<"respdu->uiMsgLen"<<respdu->uiMsgLen
            <<"respdu->uiType"<<respdu->uiType
            <<"respdu->caData"<<respdu->caData
            <<"respdu->caMsg"<<respdu->caMsg;
    free(respdu);
    respdu=nullptr;
}

PDU *MyTcpSocket::readMsg()
{
    qDebug() <<"receiveMsg接收消息长度"<<this->bytesAvailable();
    uint uiPDULen=0;
    this->read((char *)&uiPDULen,sizeof (uint));//先读出总长度
    uint uiMsgLen=uiPDULen-sizeof(PDU);
    PDU* pdu=mkPDU(uiMsgLen);
    this->read((char *)pdu+sizeof(uint),uiPDULen-sizeof(uint));//读出剩下的内容
    return pdu;
}

PDU *MyTcpSocket::handleMsg(PDU *pdu)
{
    qDebug() <<"m_handleMsg msg pdu->uiTotalLen" <<pdu->uiTotalLen
            <<"pdu->uiMsgLen"<<pdu->uiMsgLen
            <<"pdu->uiType"<<pdu->uiType
            <<"pdu->caData"<<pdu->caData
            <<"pdu->caMsg"<<pdu->caMsg;
    PDU* respdu=NULL;
    m_handleMsg->pdu=pdu;
    switch (pdu->uiType) {//switch 判断消息类型
    case ENUM_TYPE_REGIST_REQUEST:{//处理注册请求
        respdu = m_handleMsg->handle_regist();
        break;
    }

    case ENUM_TYPE_LOGIN_REQUEST:{
        respdu = m_handleMsg->handle_login(m_strLoginName);
        break;
    }
    case ENUM_TYPE_FIND_USER_REQUEST:{
        respdu = m_handleMsg->handle_find();
        break;
    }

    case ENUM_TYPE_ONLINE_USER_REQUEST:{
        respdu = m_handleMsg->handle_onlinUser();
        break;
    }
    case ENUM_TYPE_ADD_FRIEND_REQUEST:{
        respdu = m_handleMsg->handle_addFriend();
        break;
    }
    case ENUM_TYPE_ADD_FRIEND_AGREE_REQUEST:{
        respdu = m_handleMsg->handle_addFriend_agree();
        break;
    }
    case ENUM_TYPE_FLUSH_FRIEND_REQUEST:{
        respdu = m_handleMsg->handle_flushFriend();
        break;
    }
    case ENUM_TYPE_DELETE_FRIEND_REQUEST:{
        respdu = m_handleMsg->handle_deleteFriend();
        break;
    }
    case ENUM_TYPE_CHAT_REQUEST:{
        respdu = m_handleMsg->handle_chat();
        break;
    }
    case ENUM_TYPE_MKDIR_REQUEST:{
        respdu = m_handleMsg->handle_mkdir();
        break;
    }
    case ENUM_TYPE_FLUSH_FILE_REQUEST:{
        respdu = m_handleMsg->handle_flushFile();
        break;
    }
    case ENUM_TYPE_DEL_FILE_REQUEST:{
        respdu = m_handleMsg->handle_delFile();
        break;
    }
    case ENUM_TYPE_RENAME_REQUEST:{
        respdu = m_handleMsg->handle_rename();
        break;
    }
    case ENUM_TYPE_MOVE_REQUEST:{
        respdu = m_handleMsg->handle_move();
        break;
    }
    case ENUM_TYPE_UPLOAD_FILE_INIT_REQUEST:{
        respdu = m_handleMsg->handle_uploadFileInit();
        break;
    }
    case ENUM_TYPE_UPLOAD_FILE_DATA_REQUEST:{
        respdu = m_handleMsg->handle_uploadFileData();
        break;
    }
    default: break;
    }
    return respdu;
}



void MyTcpSocket::receiveMsg()//socket中有内容就会调用槽函数
{
    qDebug() <<"receiveMsg接收消息长度"<<this->bytesAvailable();
    QByteArray data = this->readAll();
    buff.append(data);
    while(buff.size() >= int(sizeof(PDU))){
        PDU* pdu = (PDU*)buff.data();
        if(buff.size() < int(pdu->uiTotalLen))  break;
        PDU* respdu = handleMsg(pdu);
        sendMsg(respdu);
        buff.remove(0,pdu->uiTotalLen);
    }

}

void MyTcpSocket::clientOffline()
{
    OperateDB::getInstance().handleOffline(m_strLoginName.toStdString().c_str());
    MyTcpServer::getInstance().removeSocket(this);//从m_tcpSocketList中移除下线的客户端
}
