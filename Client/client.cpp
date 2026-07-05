#include "client.h"
#include "protocol.h"
#include "ui_client.h"
#include "string.h"
#include "index.h"

#include <QFile>
#include <QDebug>
#include <QHostAddress>
#include <QMessageBox>

Client::Client(QWidget *parent): QWidget(parent), ui(new Ui::Client)
{
    ui->setupUi(this);
    loadConfig();
    m_socket.connectToHost(QHostAddress(m_strIP),m_usPort);//调用函数connectToHost连接服务器
    connect(&m_socket,&QTcpSocket::connected,this,&Client::showConnect);//关联信号和槽函数
    connect(&m_socket,&QTcpSocket::readyRead,this,&Client::receiveMsg);
    m_handle_msg=new ResHandle;
}

Client::~Client()
{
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
    QString strData = QString(file.readAll());//取出数据
    qDebug() <<"strData" <<strData;
    QStringList strList = strData.split("\r\n");//根据\r\n拆分
    m_strIP=strList[0];
    m_usPort=strList[1].toUShort();
    m_rootPath=strList[2];
    qDebug() <<"m_strIP"<<m_strIP
            <<"m_usPort" <<m_usPort
            <<"m_rootPath" <<m_rootPath;
    file.close();
}

Client &Client::getInstance()//客户端类全局访问节点
{
    static Client instance;
    return instance;
}

void Client::sendMsg(PDU *pdu)
{
    m_socket.write((char *)pdu,pdu->uiTotalLen);
    qDebug() <<"Client send msg pdu->uiTotalLen" <<pdu->uiTotalLen
            <<"pdu->uiMsgLen"<<pdu->uiMsgLen
            <<"pdu->uiType"<<pdu->uiType
            <<"pdu->caData"<<pdu->caData
            <<"pdu->caData+32"<<pdu->caData+32
            <<"pdu->caMsg"<<pdu->caMsg;
    free(pdu);
    pdu=nullptr;
}



void Client::handleMsg(PDU *pdu)
{
    m_handle_msg->pdu=pdu;  
    switch (pdu->uiType) {//switch 判断消息类型
    case ENUM_TYPE_REGIST_REPOND:{//处理注册消息服务器给出的响应
        m_handle_msg->handle_regist();
        break;
    }
    case ENUM_TYPE_LOGIN_REPOND:{//处理登录消息服务器给出的响应
        qDebug()<<"1";
        m_handle_msg->handle_login();
        break;
    }
    case ENUM_TYPE_FIND_USER_REPOND:{//处理查找消息服务器给出的响应
        m_handle_msg->handle_findUser();
        break;
    }
    case ENUM_TYPE_ONLINE_USER_REPOND:{
        m_handle_msg->handle_onlineUser();
        break;
    }
    case ENUM_TYPE_ADD_FRIEND_REPOND:{
        m_handle_msg->handle_addFriendRequst();
        break;
    }
    case ENUM_TYPE_ADD_FRIEND_FORWARD:{
        m_handle_msg->handle_addFriendForward();
        break;
    }
    case ENUM_TYPE_ADD_FRIEND_AGREE_REPOND:{
        m_handle_msg->handle_addFriendAgree();
        break;
    }
    case ENUM_TYPE_FLUSH_FRIEND_REPOND:{
        m_handle_msg->handle_flushFriend();
        break;
    }
    case ENUM_TYPE_DELETE_FRIEND_REPOND:{
        m_handle_msg->handle_deleteFriend();
        break;
    }
    case ENUM_TYPE_CHAT_FORWARD:{
        m_handle_msg->handle_Chat();
        break;
    }
    case ENUM_TYPE_MKDIR_REPOND:{
        m_handle_msg->handle_Mkdir();
        break;
    }
    case ENUM_TYPE_FLUSH_FILE_REPOND:{
        m_handle_msg->handle_flushFile();
        break;
    }
    case ENUM_TYPE_DEL_FILE_REPOND:{
        m_handle_msg->handle_delFile();
        break;
    }
    case ENUM_TYPE_RENAME_REPOND:{
        m_handle_msg->handle_rename();
        break;
    }
    case ENUM_TYPE_MOVE_REPOND:{
        m_handle_msg->handle_move();
        break;
    }
    case ENUM_TYPE_UPLOAD_FILE_INIT_REPOND :{
        m_handle_msg->handle_uploadFile();
        break;
    }
    case ENUM_TYPE_UPLOAD_FILE_DATA_REPOND :{
        m_handle_msg->handle_uploadFileData();
        break;
    }
    default: break;
    }

}

void Client::showConnect()//连接到服务器的关联槽函数 打印连接成功
{
    qDebug()<<"连接成功";
}


//void Client::on_pushButton_clicked()
//{
//    QString strMsg = ui->input_LE->text();//获取文本框中内容
//    PDU* pdu = mkPDU(strMsg.toStdString().size()+1);//不能直接strMsg.size,那样中文的话不对,size得到的是字符数不是字节数
//    memcpy(&pdu->caMsg,strMsg.toStdString().c_str(),strMsg.toStdString().size());
//    pdu->uiType=ENUM_TYPE_REGIST_REQUEST;
//    m_socket.write((char*)pdu,pdu->uiTotalLen);
//    qDebug() <<"send msg pdu->uiTotalLen" <<pdu->uiTotalLen
//            <<"pdu->uiMsgLen"<<pdu->uiMsgLen
//            <<"pdu->uiType"<<pdu->uiType
//            <<"pdu->caData"<<pdu->caData
//            <<"pdu->caMsg"<<pdu->caMsg;
//    free(pdu);
//    pdu=nullptr;
//}

void Client::on_regist_PB_clicked()//注册槽函数
{
    QString strUser = ui->user_LE->text();
    QString strPwd = ui->pwd_LE->text();
    if(strUser.toStdString().size()<=0 || strUser.toStdString().size()>32
        || strPwd.toStdString().size()<=0 || strPwd.toStdString().size()>32){
        QMessageBox::critical(this,"注册","用户名或密码长度不合法");//弹窗提示
        return;
    }
    PDU* pdu=mkPDU();
    pdu->uiType=ENUM_TYPE_REGIST_REQUEST;
    memcpy(pdu->caData,strUser.toStdString().c_str(),32);
    memcpy(pdu->caData+32,strPwd.toStdString().c_str(),32);
    sendMsg(pdu);
}

void Client::on_login_PB_clicked()
{
    QString strUser = ui->user_LE->text();
    QString strPwd = ui->pwd_LE->text();
    if(strUser.toStdString().size()<=0 || strUser.toStdString().size()>32
        || strPwd.toStdString().size()<=0 || strPwd.toStdString().size()>32){
        QMessageBox::critical(this,"登录","用户名或密码长度不合法");//错误弹窗提示
        return;
    }
    m_strLoginName = strUser;
    PDU* pdu=mkPDU();
    pdu->uiType=ENUM_TYPE_LOGIN_REQUEST;
    memcpy(pdu->caData,strUser.toStdString().c_str(),32);
    memcpy(pdu->caData+32,strPwd.toStdString().c_str(),32);
    sendMsg(pdu);
}

void Client::receiveMsg()//接收消息槽函数
{
    qDebug() <<"receiveMsg接收消息长度"<<m_socket.bytesAvailable();
    QByteArray data = m_socket.readAll();
    buff.append(data);
    while( buff.size() >= int(sizeof(PDU)) ){//如果小于pdu则不可能是信息
        PDU* pdu = (PDU*)buff.data();
        if( buff.size() < int(pdu->uiTotalLen) )  break;//小于总长度是半包
        handleMsg(pdu);
        buff.remove(0,pdu->uiTotalLen);
    }
}




