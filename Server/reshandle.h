#ifndef HANDLEMSG_H
#define HANDLEMSG_H

#include "protocol.h"

#include <QString>

class MyTcpSocket;

/*
 * 服务端请求处理：每个连接一个实例，socket 指针用来拿登录名、回推消息。
 * 上传相关请求不在这里做，交给 UploadTaskManager。
 */
class ResHandle
{
public:
    PDU* pdu = nullptr;
    MyTcpSocket* socket = nullptr;

    ResHandle();
    PDU* handle_regist();
    PDU* handle_find();
    PDU* handle_login();
    PDU* handle_onlinUser();
    PDU* handle_addFriend();
    PDU* handle_addFriend_agree();
    PDU* handle_flushFriend();
    PDU* handle_deleteFriend();
    PDU* handle_chat();
    PDU* handle_mkdir();
    PDU* handle_flushFile();
    PDU* handle_delFile();
    PDU* handle_rename();
    PDU* handle_move();

private:
    QString userName() const;
    QString userRoot() const;
    bool checkPath(const QString& path) const;      // 只允许操作自己目录下的路径
};

#endif // HANDLEMSG_H
