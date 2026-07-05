#ifndef HANDLEMSG_H
#define HANDLEMSG_H

#include "protocol.h"
#include <QtGlobal>



class ResHandle
{
public:
    ResHandle();
    PDU* pdu;
    qint64 m_existingSize;
    void handle_regist();
    void handle_login();
    void handle_findUser();
    void handle_onlineUser();
    void handle_addFriendRequst();
    void handle_addFriendForward();
    void handle_addFriendAgree();
    void handle_flushFriend();
    void handle_deleteFriend();
    void handle_Chat();
    void handle_Mkdir();
    void handle_flushFile();
    void handle_delFile();
    void handle_rename();
    void handle_move();
    void handle_uploadFile();
    void handle_uploadFileData();

};

#endif // HANDLEMSG_H
