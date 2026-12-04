#include "client.h"
#include "reshandle.h"
#include "index.h"
#include "protocol.h"

#include <QDebug>
#include <QMessageBox>

void ResHandle::handle_regist()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(ret) QMessageBox::information(&Client::getInstance(), "提示", "注册成功");
    else    QMessageBox::information(&Client::getInstance(), "提示", "注册失败（用户名可能已存在）");
}

void ResHandle::handle_login()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    Client& client = Client::getInstance();

    if(!ret){
        client.m_bLoggedIn = false;
        QMessageBox::information(&client, "登录", "登录失败：用户名或密码错误");
        return;
    }

    // 首次登录：切到主界面；重连后的静默重登：只刷新数据，不重复切界面
    if(!client.m_bLoggedIn){
        client.m_bLoggedIn = true;
        Index::getInstance().show();
        client.hide();
        return;
    }

    qDebug() << "重连成功，静默重登完成，刷新好友与文件列表";
    Index::getInstance().getFriend()->flushFriend();
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_findUser()
{
    int ret = pduReadInt(pdu->caData);
    if(ret == 0)       QMessageBox::information(&Index::getInstance(), "查找", "该用户不在线");
    else if(ret == 1)  QMessageBox::information(&Index::getInstance(), "查找", "该用户在线");
    else if(ret == 2)  QMessageBox::information(&Index::getInstance(), "查找", "该用户不存在");
    else               QMessageBox::information(&Index::getInstance(), "查找", "查找失败");
}

void ResHandle::handle_onlineUser()
{
    const int count = int(pdu->uiMsgLen) / NAME_LEN;
    QStringList userList;
    char name[NAME_LEN + 1] = {'\0'};
    for(int i = 0; i < count; ++i){
        memcpy(name, pdu->caMsg + i * NAME_LEN, NAME_LEN);
        userList.append(QString::fromUtf8(name));
    }
    Index::getInstance().getFriend()->m_pOnlineUser->updateLW(userList);
}

void ResHandle::handle_addFriendRequst()
{
    const int ret = pduReadInt(pdu->caData);
    if(ret == 0)       QMessageBox::information(&Index::getInstance(), "添加好友", "该用户不在线");
    else if(ret == -1) QMessageBox::information(&Index::getInstance(), "添加好友", "操作失败，请稍后重试");
    else if(ret == -2) QMessageBox::information(&Index::getInstance(), "添加好友", "该用户已是好友");
}

void ResHandle::handle_addFriendForward()//目标客户端：弹窗询问是否接受
{
    char caCurName[NAME_LEN + 1] = {'\0'};
    memcpy(caCurName, pdu->caData, NAME_LEN);

    const int ret = QMessageBox::question(&Index::getInstance(), "添加好友请求",
                                        QString("%1 请求添加您为好友，是否同意？").arg(QString::fromUtf8(caCurName)));
    if(ret != QMessageBox::Yes) return;

    PDU* respdu = mkPDU();
    memcpy(respdu->caData, pdu->caData, 64);
    respdu->uiType = ENUM_TYPE_ADD_FRIEND_AGREE_REQUEST;
    Client::getInstance().sendMsg(respdu);
}

void ResHandle::handle_addFriendAgree()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(ret){
        Index::getInstance().getFriend()->flushFriend();
    } else {
        QMessageBox::information(&Client::getInstance(), "好友添加请求", "好友添加失败");
    }
}

void ResHandle::handle_flushFriend()
{
    const int count = int(pdu->uiMsgLen) / NAME_LEN;
    QStringList friendList;
    char name[NAME_LEN + 1] = {'\0'};
    for(int i = 0; i < count; ++i){
        memcpy(name, pdu->caMsg + i * NAME_LEN, NAME_LEN);
        friendList.append(QString::fromUtf8(name));
    }
    Index::getInstance().getFriend()->update_LW(friendList);
}

void ResHandle::handle_deleteFriend()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(!ret) QMessageBox::information(&Client::getInstance(), "删除好友", "好友删除失败");
    Index::getInstance().getFriend()->flushFriend();
}

void ResHandle::handle_Chat()
{
    Chat* chat = Index::getInstance().getFriend()->m_pChat;
    if(chat->isHidden()) chat->show();

    char caChatName[NAME_LEN + 1] = {'\0'};
    memcpy(caChatName, pdu->caData, NAME_LEN);

    const QString text = QString::fromUtf8(pdu->caMsg, int(pdu->uiMsgLen));
    chat->updateShow_TE(QString("%1: %2").arg(QString::fromUtf8(caChatName)).arg(text));
    chat->m_strChatName = QString::fromUtf8(caChatName);
}

void ResHandle::handle_Mkdir()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(), "提示", "文件夹创建失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_flushFile()
{
    const int count = int(pdu->uiMsgLen) / int(sizeof(FileInfo));
    QList<FileInfo*> fileInfoList;
    for(int i = 0; i < count; ++i){
        FileInfo* info = new FileInfo;
        memcpy(info, pdu->caMsg + i * sizeof(FileInfo), sizeof(FileInfo));
        fileInfoList.append(info);
    }
    Index::getInstance().getFile()->updateFileList(fileInfoList);
}

void ResHandle::handle_delFile()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(), "删除", "删除失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_rename()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(), "重命名", "重命名失败");
    Index::getInstance().getFile()->flushFile();
}

void ResHandle::handle_move()
{
    bool ret = false;
    memcpy(&ret, pdu->caData, sizeof(bool));
    if(!ret) QMessageBox::information(&Index::getInstance(), "移动", "移动失败");
    Index::getInstance().getFile()->flushFile();
}
