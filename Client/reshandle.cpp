#include "client.h"
#include "reshandle.h"
#include "index.h"
#include "protocol.h"
#include "uploadrecord.h"
#include <QDebug>
#include <QMessageBox>

ResHandle::ResHandle()
{

}

void ResHandle::handle_regist()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof(bool));
    if(ret) QMessageBox::information(&Client::getInstance(),"提示","注册成功");
    else QMessageBox::information(&Client::getInstance(),"提示","注册失败");
}

void ResHandle::handle_login()
{
    bool ret;    
    memcpy(&ret,pdu->caData,sizeof(bool));    
    qDebug()<<"客户端接收到服务器响应ret:"<<ret;
    if(ret){
        Index::getInstance().show();//登录成功后显示首页        
        Client::getInstance().hide();//隐藏当前登录/注册页面
    }
    else QMessageBox::information(&Client::getInstance(),"登录","登录失败");
}

void ResHandle::handle_findUser()
{
    int ret;
    memcpy(&ret,pdu->caData,sizeof(int));
    qDebug()<<"客户端接收到服务器响应ret:"<<ret;
    if(ret==0) QMessageBox::information(&Index::getInstance(),"查找","该用户不在线");
    else if(ret==1) QMessageBox::information(&Index::getInstance(),"查找","该用户在线");
    else if(ret==2) QMessageBox::information(&Index::getInstance(),"查找","该用户不存在");
    else if(ret==-1)QMessageBox::information(&Index::getInstance(),"查找","查找失败");
}

void ResHandle::handle_onlineUser()
{
    uint uiMsgLen=pdu->uiMsgLen/32;
    char mem[32];
    QStringList strUserList;
    for(uint i=0;i<uiMsgLen;i++){
        memcpy(mem,pdu->caMsg+i*32,32);
        qDebug()<<mem;
        strUserList.append(mem);
    }
    Index::getInstance().getFriend()->m_pOnlineUser->updateLW(strUserList);
}

void ResHandle::handle_addFriendRequst()
{
    int ret;
    memcpy(&ret,pdu->caData,sizeof (int));
    qDebug()<<"客户端添加好友请求接收到服务器响应ret:"<<ret;
    if(ret==0) QMessageBox::information(&Index::getInstance(),"添加好友","该用户不在线");
    else if(ret==-1) QMessageBox::information(&Index::getInstance(),"添加好友","错误:请联系开发人员");
    else if(ret==-2) QMessageBox::information(&Index::getInstance(),"添加好友","该用户已是好友");
}

void ResHandle::handle_addFriendForward()//目标客户端 弹窗提示是否接受好友请求
{
    char caCurName[32]={'\0'};
    memcpy(caCurName,pdu->caData,32);
    int ret=QMessageBox::question(&Index::getInstance(),"添加好友请求",QString("%1 请求添加您为好友,是否同意?").arg(caCurName));
    if(ret!=QMessageBox::Yes) return;
    PDU* respdu=mkPDU();
    memcpy(respdu->caData,pdu->caData,64);//同意添加好友 再次向服务器发送双方用户名
    respdu->uiType=ENUM_TYPE_ADD_FRIEND_AGREE_REQUEST;
    Client::getInstance().sendMsg(respdu);
}

void ResHandle::handle_addFriendAgree()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof(bool));
    qDebug()<<"handle_addFriendAgree ret:"<<ret;
    if(ret){
        Index::getInstance().getFriend()->flushFriend();
    }
    else {
        QMessageBox::information(&Client::getInstance(),"好友添加请求","好友添加失败");
    }
}

void ResHandle::handle_flushFriend()
{
    QStringList friendList;
    char cTemp[32]={'\0'};
    for(uint i=0;i<pdu->uiMsgLen/32;i++)
    {
        memcpy(cTemp,pdu->caMsg+i*32,32);
        friendList.append(cTemp);
    }
    Index::getInstance().getFriend()->update_LW(friendList);
}

void ResHandle::handle_deleteFriend()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof (bool));
    if(ret==false) QMessageBox::information(&Client::getInstance(),"删除好友","好友删除失败");
    Index::getInstance().getFriend()->flushFriend();
}

void ResHandle::handle_Chat()
{
    Chat* chat = Index::getInstance().getFriend()->m_pChat;
    if(chat->isHidden()) chat->show();
    char caChatName[32]={'\0'};
    memcpy(caChatName,pdu->caData,32);
    chat->updateShow_TE(QString("%1:%2").arg(caChatName).arg(pdu->caMsg));
    chat->m_strChatName=caChatName;
}

void ResHandle::handle_Mkdir()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(),"提示","文件夹创建失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_flushFile()
{
    int iCount = pdu->uiMsgLen/sizeof (FileInfo);
    QList<FileInfo*> fileInfoList;
    for(int i=0;i<iCount;i++){
        FileInfo* pFileInfo = new FileInfo;
        memcpy(pFileInfo,pdu->caMsg+i*sizeof (FileInfo),sizeof(FileInfo));
        fileInfoList.append(pFileInfo);
    }
    Index::getInstance().getFile()->updateFileList(fileInfoList);
}

void ResHandle::handle_delFile()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(),"删除","删除文件失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_rename()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(),"重命名","重命名文件失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_move()
{
    bool ret;
    memcpy(&ret,pdu->caData,sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(),"移动文件","移动文件失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_uploadFile()
{
    // 解析服务器返回的已存在文件大小
    qint64 existingSize;
    memcpy(&existingSize, pdu->caData, sizeof(qint64));
    m_existingSize = existingSize;

    // 保存本地已上传记录，续传时使用
    UploadRecord::setOffset(Index::getInstance().getFile()->m_strFileLocalPath, existingSize);

    // 如果服务器已存在文件，直接开始续传
    if(existingSize > 0) {
        Index::getInstance().getFile()->uploadFileData();
    }
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_uploadFileData()
{
    QMessageBox::information(&Index::getInstance(),"上传文件","文件上传成功");
    Index::getInstance().getFile()->flushFile();
}

