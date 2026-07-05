#ifndef HANDLEMSG_H
#define HANDLEMSG_H

#include "protocol.h"

#include <QFile>
#include <QString>



class ResHandle
{
public:
    PDU* pdu;
    qint64 m_ifileSize;
    qint64 m_ireceiveSize;
    QFile m_file;

    ResHandle();    
    PDU* handle_regist();
    PDU* handle_find();
    PDU* handle_login(QString& loginName);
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
    PDU* handle_uploadFileInit();
    PDU* handle_uploadFileData();
};

#endif // HANDLEMSG_H
