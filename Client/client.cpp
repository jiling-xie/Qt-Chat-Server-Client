#include "client.h"
#include "protocol.h"
#include "ui_client.h"
#include "index.h"
#include "uploadtask.h"

#include <QFile>
#include <QDebug>
#include <QHostAddress>
#include <QMessageBox>
#include <QRandomGenerator>
#include <QDateTime>

Client::Client(QWidget *parent) : QWidget(parent), ui(new Ui::Client)
{
    ui->setupUi(this);
    loadConfig();

    m_heartbeatTimer = new QTimer(this);
    m_heartbeatTimer->setInterval(HEARTBEAT_INTERVAL_MS);
    connect(m_heartbeatTimer, &QTimer::timeout, this, &Client::onHeartbeatTimeout);

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout, this, &Client::tryReconnect);

    connect(&m_socket, &QTcpSocket::connected, this, &Client::showConnect);
    connect(&m_socket, &QTcpSocket::readyRead, this, &Client::receiveMsg);
    connect(&m_socket, &QTcpSocket::disconnected, this, &Client::onDisconnected);
    connect(&m_socket,
            static_cast<void(QAbstractSocket::*)(QAbstractSocket::SocketError)>(&QAbstractSocket::error),
            this, &Client::onSocketError);

    m_handle_msg = new ResHandle;

    m_socket.connectToHost(QHostAddress(m_strIP), m_usPort);
}

Client::~Client()
{
    m_heartbeatTimer->stop();
    m_reconnectTimer->stop();
    delete ui;
    delete m_handle_msg;
}

void Client::loadConfig()//加载配置文件
{
    QFile file(":/socket.config");//创建文件对象
    if(!file.open(QIODevice::ReadOnly)){//打开模式
        qDebug() <<"loadConfig 文件打开失败";
        return;
    }
    QString strData = QString::fromUtf8(file.readAll());
    QStringList strList = strData.split("\r\n", QString::SkipEmptyParts);
    if(strList.size() < 3){
        qDebug() << "loadConfig 配置项不足";
        return;
    }
    m_strIP = strList[0].trimmed();
    m_usPort = quint16(strList[1].trimmed().toUShort());
    m_rootPath = strList[2].trimmed();
    qDebug() << "配置" << m_strIP << m_usPort << m_rootPath;
    file.close();
}

Client &Client::getInstance()//客户端类全局访问节点
{
    static Client instance;
    return instance;
}

void Client::sendMsg(PDU *pdu)
{
    if(pdu == nullptr) return;

    // 连接不可用时直接丢弃，避免在已关闭的 socket 上堆积
    if(m_socket.state() != QAbstractSocket::ConnectedState){
        free(pdu);
        return;
    }

    const qint64 written = m_socket.write((const char*)pdu, pdu->uiTotalLen);
    if(written != qint64(pdu->uiTotalLen)){
        qDebug() << "sendMsg 写入不完整" << written << pdu->uiTotalLen;
    }
    free(pdu);
}

void Client::showConnect()
{
    qDebug() << "连接成功";
    m_missCount = 0;
    m_reconnectDelay = 1000;
    m_reconnectTimer->stop();
    m_heartbeatTimer->start();

    // 断线重连后服务端会话已失效，需要重新登录
    if(!m_strLoginName.isEmpty() && !m_strPwd.isEmpty()){
        tryRelogin();
    }
}

void Client::tryRelogin()
{
    PDU* pdu = mkPDU();
    pdu->uiType = ENUM_TYPE_LOGIN_REQUEST;
    memcpy(pdu->caData, m_strLoginName.toUtf8().constData(),
           size_t(qMin(m_strLoginName.toUtf8().size(), NAME_LEN)));
    memcpy(pdu->caData + NAME_LEN, m_strPwd.toUtf8().constData(),
           size_t(qMin(m_strPwd.toUtf8().size(), NAME_LEN)));
    sendMsg(pdu);
}

void Client::onHeartbeatTimeout()
{
    m_missCount++;
    if(m_missCount >= HEARTBEAT_MAX_MISS){
        qDebug() << "心跳连续无响应，判定连接已断";
        m_heartbeatTimer->stop();
        m_socket.abort();          // 触发 disconnected -> 进入重连
        onDisconnected();
        return;
    }

    PDU* pdu = mkPDU();
    pdu->uiType = ENUM_TYPE_HEARTBEAT_REQUEST;
    pduWriteInt64(pdu->caData, QDateTime::currentMSecsSinceEpoch());
    sendMsg(pdu);
}

void Client::onSocketError(QAbstractSocket::SocketError err)
{
    qDebug() << "socket error" << err << m_socket.errorString();
    if(m_socket.state() == QAbstractSocket::UnconnectedState){
        onDisconnected();
    }
}

void Client::onDisconnected()
{
    m_heartbeatTimer->stop();
    m_bLoggedIn = false;

    if(!m_reconnectTimer->isActive()){
        m_reconnectTimer->start(m_reconnectDelay);
    }
}

void Client::tryReconnect()
{
    if(m_socket.state() != QAbstractSocket::UnconnectedState){
        return;
    }

    buff.clear();                  // 丢掉半包残留，避免新旧数据拼接
    m_socket.abort();
    qDebug() << "尝试重连" << m_strIP << m_usPort;
    m_socket.connectToHost(QHostAddress(m_strIP), m_usPort);

    // 指数退避 + 抖动，封顶 30s，避免服务端重启时所有客户端同时回来
    m_reconnectDelay = qMin(m_reconnectDelay * 2, 30000);
    const int jitter = QRandomGenerator::global()->bounded(m_reconnectDelay / 5 + 1);
    m_reconnectTimer->start(m_reconnectDelay + jitter);
}

void Client::handleMsg(PDU *pdu)
{
    switch (pdu->uiType) {
    case ENUM_TYPE_HEARTBEAT_REPOND:
        m_missCount = 0;
        break;

    // 上传相关的响应统一交给当前上传任务处理
    case ENUM_TYPE_CHECK_FILE_REPOND:
    case ENUM_TYPE_UPLOAD_CHUNK_REPOND:
    case ENUM_TYPE_UPLOAD_DONE_REPOND:
    case ENUM_TYPE_UPLOAD_PROGRESS_FORWARD:
    case ENUM_TYPE_UPLOAD_TAKEOVER_FORWARD:
        if(m_uploadTask != nullptr){
            m_uploadTask->handlePdu(pdu);
        }
        break;

    case ENUM_TYPE_REGIST_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_regist();
        break;
    case ENUM_TYPE_LOGIN_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_login();
        break;
    case ENUM_TYPE_FIND_USER_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_findUser();
        break;
    case ENUM_TYPE_ONLINE_USER_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_onlineUser();
        break;
    case ENUM_TYPE_ADD_FRIEND_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_addFriendRequst();
        break;
    case ENUM_TYPE_ADD_FRIEND_FORWARD:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_addFriendForward();
        break;
    case ENUM_TYPE_ADD_FRIEND_AGREE_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_addFriendAgree();
        break;
    case ENUM_TYPE_FLUSH_FRIEND_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_flushFriend();
        break;
    case ENUM_TYPE_DELETE_FRIEND_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_deleteFriend();
        break;
    case ENUM_TYPE_CHAT_FORWARD:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_Chat();
        break;
    case ENUM_TYPE_MKDIR_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_Mkdir();
        break;
    case ENUM_TYPE_FLUSH_FILE_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_flushFile();
        break;
    case ENUM_TYPE_DEL_FILE_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_delFile();
        break;
    case ENUM_TYPE_RENAME_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_rename();
        break;
    case ENUM_TYPE_MOVE_REPOND:
        m_handle_msg->pdu = pdu;
        m_handle_msg->handle_move();
        break;
    default:
        break;
    }
}

void Client::on_regist_PB_clicked()
{
    QString strUser = ui->user_LE->text();
    QString strPwd = ui->pwd_LE->text();
    if(strUser.toUtf8().size() <= 0 || strUser.toUtf8().size() > NAME_LEN
        || strPwd.toUtf8().size() <= 0 || strPwd.toUtf8().size() > NAME_LEN){
        QMessageBox::critical(this, "注册", "用户名或密码长度不合法");
        return;
    }
    PDU* pdu = mkPDU();
    pdu->uiType = ENUM_TYPE_REGIST_REQUEST;
    memcpy(pdu->caData, strUser.toUtf8().constData(), size_t(strUser.toUtf8().size()));
    memcpy(pdu->caData + NAME_LEN, strPwd.toUtf8().constData(), size_t(strPwd.toUtf8().size()));
    sendMsg(pdu);
}

void Client::on_login_PB_clicked()
{
    QString strUser = ui->user_LE->text();
    QString strPwd = ui->pwd_LE->text();
    if(strUser.toUtf8().size() <= 0 || strUser.toUtf8().size() > NAME_LEN
        || strPwd.toUtf8().size() <= 0 || strPwd.toUtf8().size() > NAME_LEN){
        QMessageBox::critical(this, "登录", "用户名或密码长度不合法");
        return;
    }

    m_strLoginName = strUser;
    m_strPwd = strPwd;

    PDU* pdu = mkPDU();
    pdu->uiType = ENUM_TYPE_LOGIN_REQUEST;
    memcpy(pdu->caData, strUser.toUtf8().constData(), size_t(strUser.toUtf8().size()));
    memcpy(pdu->caData + NAME_LEN, strPwd.toUtf8().constData(), size_t(strPwd.toUtf8().size()));
    sendMsg(pdu);
}

void Client::receiveMsg()
{
    buff.append(m_socket.readAll());
    m_missCount = 0;               // 收到任何数据都说明链路存活

    while(buff.size() >= int(sizeof(PDU))){
        PDU* pdu = (PDU*)buff.data();

        // 长度校验：过小的包非法，过大的包直接断连，避免缓冲被撑爆
        if(pdu->uiTotalLen < sizeof(PDU) || pdu->uiTotalLen > uint(MAX_PACKET_SIZE)){
            qDebug() << "非法包长度" << pdu->uiTotalLen << "，断开连接";
            buff.clear();
            m_socket.abort();
            return;
        }
        if(uint(buff.size()) < pdu->uiTotalLen) break;   // 半包，等下一次

        handleMsg(pdu);
        buff.remove(0, int(pdu->uiTotalLen));
    }
}

PDU* Client::readMsg()
{
    return nullptr;                // 组包走 buff，保留接口仅为兼容旧调用
}
