#include "mytcpsocket.h"
#include "mytcpserver.h"
#include "operatedb.h"
#include "protocol.h"
#include "uploadtask.h"

#include <QDateTime>
#include <QDebug>


MyTcpSocket::MyTcpSocket()
{
    connect(this,&QTcpSocket::readyRead,this,&MyTcpSocket::receiveMsg);
    connect(this,&QTcpSocket::disconnected,this,&MyTcpSocket::clientOffline);
    m_handleMsg = new ResHandle;
    m_handleMsg->socket = this;
}

MyTcpSocket::~MyTcpSocket()
{
    delete m_handleMsg;
}

void MyTcpSocket::sendMsg(PDU *respdu)
{
    if(respdu == nullptr) return;
    this->write((char*)respdu, respdu->uiTotalLen);
    free(respdu);
}

PDU *MyTcpSocket::readMsg()
{
    return nullptr;      // 组包由 receiveMsg 的 buff 完成，保留接口
}

PDU *MyTcpSocket::handleMsg(PDU *pdu)
{
    PDU* respdu = NULL;
    m_handleMsg->pdu = pdu;

    switch (pdu->uiType) {
    case ENUM_TYPE_HEARTBEAT_REQUEST:{
        // 原样回带时间戳，客户端据此算 RTT；只要回包就说明链路活着
        PDU* p = mkPDU();
        p->uiType = ENUM_TYPE_HEARTBEAT_REPOND;
        memcpy(p->caData, pdu->caData, 8);
        respdu = p;
        break;
    }
    case ENUM_TYPE_REGIST_REQUEST:
        respdu = m_handleMsg->handle_regist();
        break;
    case ENUM_TYPE_LOGIN_REQUEST:
        respdu = m_handleMsg->handle_login();
        break;
    case ENUM_TYPE_FIND_USER_REQUEST:
        respdu = m_handleMsg->handle_find();
        break;
    case ENUM_TYPE_ONLINE_USER_REQUEST:
        respdu = m_handleMsg->handle_onlinUser();
        break;
    case ENUM_TYPE_ADD_FRIEND_REQUEST:
        respdu = m_handleMsg->handle_addFriend();
        break;
    case ENUM_TYPE_ADD_FRIEND_AGREE_REQUEST:
        respdu = m_handleMsg->handle_addFriend_agree();
        break;
    case ENUM_TYPE_FLUSH_FRIEND_REQUEST:
        respdu = m_handleMsg->handle_flushFriend();
        break;
    case ENUM_TYPE_DELETE_FRIEND_REQUEST:
        respdu = m_handleMsg->handle_deleteFriend();
        break;
    case ENUM_TYPE_CHAT_REQUEST:
        respdu = m_handleMsg->handle_chat();
        break;
    case ENUM_TYPE_MKDIR_REQUEST:
        respdu = m_handleMsg->handle_mkdir();
        break;
    case ENUM_TYPE_FLUSH_FILE_REQUEST:
        respdu = m_handleMsg->handle_flushFile();
        break;
    case ENUM_TYPE_DEL_FILE_REQUEST:
        respdu = m_handleMsg->handle_delFile();
        break;
    case ENUM_TYPE_RENAME_REQUEST:
        respdu = m_handleMsg->handle_rename();
        break;
    case ENUM_TYPE_MOVE_REQUEST:
        respdu = m_handleMsg->handle_move();
        break;

    // 上传相关：全部交给任务管理器，避免状态散落在 socket 上
    case ENUM_TYPE_CHECK_FILE_REQUEST:
        respdu = UploadTaskManager::getInstance().handleCheckFile(this, pdu);
        break;
    case ENUM_TYPE_UPLOAD_CHUNK_REQUEST:
        respdu = UploadTaskManager::getInstance().handleChunk(this, pdu);
        break;
    case ENUM_TYPE_UPLOAD_CANCEL_REQUEST:
        respdu = UploadTaskManager::getInstance().handleCancel(this, pdu);
        break;

    default:
        qDebug() << "未知消息类型" << pdu->uiType;
        break;
    }
    return respdu;
}



void MyTcpSocket::receiveMsg()
{
    QByteArray data = this->readAll();
    buff.append(data);
    m_lastActive = QDateTime::currentMSecsSinceEpoch();

    while(buff.size() >= int(sizeof(PDU))){
        PDU* pdu = (PDU*)buff.data();

        // 长度合法性：过短的包结构不完整，过大的包直接断开，防止缓冲被撑爆
        if(pdu->uiTotalLen < sizeof(PDU) || pdu->uiTotalLen > uint(MAX_PACKET_SIZE)){
            qDebug() << "非法包长度" << pdu->uiTotalLen << "，断开连接";
            buff.clear();
            this->abort();
            return;
        }
        if(uint(buff.size()) < pdu->uiTotalLen) break;   // 半包，等下一次

        PDU* respdu = handleMsg(pdu);
        sendMsg(respdu);
        buff.remove(0, int(pdu->uiTotalLen));
    }
}

void MyTcpSocket::clientOffline()
{
    if(!m_strLoginName.isEmpty()){
        OperateDB::getInstance().handleOffline(m_strLoginName.toStdString().c_str());
        // 未完成的上传任务移交给仍在线的参与者
        UploadTaskManager::getInstance().onSocketClosed(m_strLoginName);
    }
    MyTcpServer::getInstance().removeSocket(this);
}
