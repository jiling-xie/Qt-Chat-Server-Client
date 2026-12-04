#ifndef HANDLEMSG_H
#define HANDLEMSG_H

#include "protocol.h"

#include <QtGlobal>

/*
 * 客户端响应处理：只负责把服务器回包解析出来并驱动 UI。
 * 上传相关的回包由 UploadTask 直接处理，不经过这里。
 */
class ResHandle
{
public:
    ResHandle() = default;

    PDU* pdu = nullptr;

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
};

#endif // HANDLEMSG_H
