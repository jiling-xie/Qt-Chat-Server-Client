#include "reshandle.h"
#include "mytcpserver.h"
#include "mytcpsocket.h"
#include "operatedb.h"
#include "server.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>

namespace {

/* 名字字段是 32 字节定长，按 UTF-8 边界截断，避免把汉字截成半个 */
void copyName(char* dst, const QString& name)
{
    const QByteArray utf8 = name.toUtf8();
    int len = utf8.size();
    if(len > NAME_LEN){
        len = NAME_LEN;
        while(len > 0 && (uchar(utf8.at(len)) & 0xC0) == 0x80) --len;   // 退到字符起始字节
    }
    memset(dst, 0, NAME_LEN);
    memcpy(dst, utf8.constData(), size_t(len));
}

QString nameFromField(const char* src, int len)
{
    int n = 0;
    while(n < len && src[n] != '\0') ++n;
    return QString::fromUtf8(src, n);
}

/* caMsg 里的路径可能带尾部 \0，按实际长度取到第一个 \0 为止 */
QString pathFromMsg(const PDU* pdu)
{
    int n = 0;
    while(n < int(pdu->uiMsgLen) && pdu->caMsg[n] != '\0') ++n;
    return QDir::cleanPath(QString::fromUtf8(pdu->caMsg, n));
}

} // namespace

ResHandle::ResHandle()
{
}

QString ResHandle::userName() const
{
    return socket ? socket->m_strLoginName : QString();
}

QString ResHandle::userRoot() const
{
    return QDir::cleanPath(QString("%1/%2").arg(Server::getInstance().m_rootPath).arg(userName()));
}

bool ResHandle::checkPath(const QString &path) const
{
    if(userName().isEmpty()) return false;
    const QString clean = QDir::cleanPath(path);
    return clean == userRoot() || clean.startsWith(userRoot() + "/");
}

PDU *ResHandle::handle_regist()
{
    const QString name = nameFromField(pdu->caData, NAME_LEN);
    const QString pwd = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);
    qDebug() << "注册" << name;

    bool ret = OperateDB::getInstance().handleRegist(name.toUtf8().constData(),
                                                     pwd.toUtf8().constData());
    if(ret){
        const QString path = QString("%1/%2").arg(Server::getInstance().m_rootPath).arg(name);
        QDir dir;
        if(!dir.mkpath(path)){
            qDebug() << "创建用户目录失败" << path;
        }
    }

    PDU* respdu = mkPDU();
    memcpy(respdu->caData, &ret, sizeof(bool));
    respdu->uiType = ENUM_TYPE_REGIST_REPOND;
    return respdu;
}

PDU *ResHandle::handle_find()
{
    const QString name = nameFromField(pdu->caData, NAME_LEN);
    int ret = OperateDB::getInstance().handleFindUser(name.toUtf8().constData());
    PDU* respdu = mkPDU();
    pduWriteInt(respdu->caData, ret);
    respdu->uiType = ENUM_TYPE_FIND_USER_REPOND;
    return respdu;
}

PDU *ResHandle::handle_login()
{
    if(pdu == nullptr || socket == nullptr) return nullptr;

    const QString name = nameFromField(pdu->caData, NAME_LEN);
    const QString pwd = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);

    bool ret = OperateDB::getInstance().handleLogin(name.toUtf8().constData(),
                                                    pwd.toUtf8().constData());
    if(ret){
        socket->m_strLoginName = name;      // 登录成功后连接才具备身份
        const QString path = QString("%1/%2").arg(Server::getInstance().m_rootPath).arg(name);
        QDir().mkpath(path);
        qDebug() << "登录成功" << name << socket->peerAddress().toString();
    }

    PDU* respdu = mkPDU();
    memcpy(respdu->caData, &ret, sizeof(bool));
    respdu->uiType = ENUM_TYPE_LOGIN_REPOND;
    return respdu;
}

PDU *ResHandle::handle_onlinUser()
{
    QStringList resList = OperateDB::getInstance().handleOnlineUser();
    PDU* respdu = mkPDU(uint(resList.size() * NAME_LEN));
    for(int i = 0; i < resList.size(); ++i){
        copyName(respdu->caMsg + i * NAME_LEN, resList[i]);
    }
    respdu->uiType = ENUM_TYPE_ONLINE_USER_REPOND;
    return respdu;
}

PDU *ResHandle::handle_addFriend()
{
    const QString curName = nameFromField(pdu->caData, NAME_LEN);
    const QString tarName = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);

    const int ret = OperateDB::getInstance().handleAddFriend(curName.toUtf8().constData(),
                                                             tarName.toUtf8().constData());
    if(ret == 1){
        // 对方在线：转发一份副本（原 pdu 指向接收缓冲，不能直接释放）
        PDU* forwardPdu = mkPDU(pdu->uiMsgLen);
        memcpy(forwardPdu->caData, pdu->caData, 64);
        if(pdu->uiMsgLen > 0){
            memcpy(forwardPdu->caMsg, pdu->caMsg, pdu->uiMsgLen);
        }
        forwardPdu->uiType = ENUM_TYPE_ADD_FRIEND_FORWARD;
        MyTcpServer::getInstance().forward(forwardPdu, tarName.toUtf8().constData());
        return nullptr;
    }

    PDU* respdu = mkPDU();
    pduWriteInt(respdu->caData, ret);
    respdu->uiType = ENUM_TYPE_ADD_FRIEND_REPOND;
    return respdu;
}

PDU *ResHandle::handle_addFriend_agree()
{
    const QString curName = nameFromField(pdu->caData, NAME_LEN);
    const QString tarName = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);

    bool ret = OperateDB::getInstance().handleAddFriendAgree(curName.toUtf8().constData(),
                                                             tarName.toUtf8().constData());

    // 请求方也要收到结果，好刷新好友列表
    PDU* notify = mkPDU();
    memcpy(notify->caData, &ret, sizeof(bool));
    notify->uiType = ENUM_TYPE_ADD_FRIEND_AGREE_REPOND;
    MyTcpServer::getInstance().sendTo(curName, notify);

    PDU* respdu = mkPDU();
    memcpy(respdu->caData, &ret, sizeof(bool));
    respdu->uiType = ENUM_TYPE_ADD_FRIEND_AGREE_REPOND;
    return respdu;
}

PDU *ResHandle::handle_flushFriend()
{
    QStringList res = OperateDB::getInstance().handleFlushFriend(userName().toUtf8().constData());
    PDU* respdu = mkPDU(uint(res.size() * NAME_LEN));
    respdu->uiType = ENUM_TYPE_FLUSH_FRIEND_REPOND;
    for(int i = 0; i < res.size(); ++i){
        copyName(respdu->caMsg + i * NAME_LEN, res[i]);
    }
    return respdu;
}

PDU *ResHandle::handle_deleteFriend()
{
    const QString curName = nameFromField(pdu->caData, NAME_LEN);
    const QString tarName = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);
    bool ret = OperateDB::getInstance().handleDeleteFriend(curName.toUtf8().constData(),
                                                           tarName.toUtf8().constData());
    PDU* respdu = mkPDU();
    respdu->uiType = ENUM_TYPE_DELETE_FRIEND_REPOND;
    memcpy(respdu->caData, &ret, sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_chat()
{
    const QString tarName = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);

    PDU* forwardPdu = mkPDU(pdu->uiMsgLen);
    memcpy(forwardPdu->caData, pdu->caData, 64);
    if(pdu->uiMsgLen > 0){
        memcpy(forwardPdu->caMsg, pdu->caMsg, pdu->uiMsgLen);
    }
    forwardPdu->uiType = ENUM_TYPE_CHAT_FORWARD;
    MyTcpServer::getInstance().forward(forwardPdu, tarName.toUtf8().constData());
    return nullptr;
}

PDU *ResHandle::handle_mkdir()
{
    const QString name = nameFromField(pdu->caData, NAME_LEN);
    const QString base = pathFromMsg(pdu);
    const QString path = base + "/" + name;

    bool ret = false;
    if(checkPath(path) && !name.isEmpty() && !name.contains('/')){
        ret = QDir().mkpath(path);
    } else {
        qDebug() << "mkdir 路径非法" << path;
    }

    PDU* respdu = mkPDU();
    memcpy(respdu->caData, &ret, sizeof(bool));
    respdu->uiType = ENUM_TYPE_MKDIR_REPOND;
    return respdu;
}

PDU *ResHandle::handle_flushFile()
{
    const QString path = pathFromMsg(pdu);
    QList<QString> dirs;
    QList<QString> files;

    if(checkPath(path)){
        QDir dir(path);
        if(dir.exists()){
            const QFileInfoList list = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for(const QFileInfo& info : list){
                dirs.append(info.fileName());
            }
        }
        const int uid = OperateDB::getInstance().userId(userName());
        if(uid >= 0){
            const QList<DbFileEntry> entries = OperateDB::getInstance().listUserFiles(uid, path);
            for(const DbFileEntry& entry : entries){
                files.append(entry.name);
            }
        }
    } else {
        qDebug() << "flushFile 路径非法" << path;
    }

    const int total = dirs.size() + files.size();
    PDU* respdu = mkPDU(uint(total * sizeof(FileInfo)));
    respdu->uiType = ENUM_TYPE_FLUSH_FILE_REPOND;

    int index = 0;
    for(const QString& name : dirs){
        FileInfo* info = (FileInfo*)(respdu->caMsg + index * sizeof(FileInfo));
        info->iFileType = 0;
        copyName(info->caName, name);
        ++index;
    }
    for(const QString& name : files){
        FileInfo* info = (FileInfo*)(respdu->caMsg + index * sizeof(FileInfo));
        info->iFileType = 1;
        copyName(info->caName, name);
        ++index;
    }
    return respdu;
}

PDU *ResHandle::handle_delFile()
{
    const QString path = pathFromMsg(pdu);
    bool ret = false;

    if(checkPath(path) && path != userRoot()){
        const int uid = OperateDB::getInstance().userId(userName());
        const QFileInfo info(path);

        if(info.isDir()){
            ret = QDir(path).removeRecursively();
            if(ret && uid >= 0){
                OperateDB::getInstance().removeFilesUnderDir(uid, path);
            }
        } else {
            QString storePath;
            int refCount = 0;
            ret = OperateDB::getInstance().removeUserFile(uid, info.absolutePath(), info.fileName(),
                                                          nullptr, &storePath, &refCount);
            // 最后一条引用被删掉时，物理文件也删掉
            if(ret && refCount <= 0 && !storePath.isEmpty()){
                QFile::remove(storePath);
            }
            if(!ret && QFile::exists(path)){
                ret = QFile::remove(path);      // 兼容老数据：文件直接放在用户目录里
            }
        }
    } else {
        qDebug() << "delFile 路径非法" << path;
    }

    PDU* respdu = mkPDU();
    respdu->uiType = ENUM_TYPE_DEL_FILE_REPOND;
    memcpy(respdu->caData, &ret, sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_rename()
{
    const QString oldName = nameFromField(pdu->caData, NAME_LEN);
    const QString newName = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);
    const QString base = pathFromMsg(pdu);

    bool ret = false;
    if(checkPath(base) && !newName.isEmpty() && !newName.contains('/')){
        const QString oldPath = base + "/" + oldName;
        const QString newPath = base + "/" + newName;

        if(QFileInfo(oldPath).isDir()){
            ret = QDir().rename(oldPath, newPath);
            if(ret){
                const int uid = OperateDB::getInstance().userId(userName());
                if(uid >= 0) OperateDB::getInstance().cascadeDirRename(uid, oldPath, newPath);
            }
        } else {
            const int uid = OperateDB::getInstance().userId(userName());
            ret = uid >= 0 && OperateDB::getInstance().renameUserFile(uid, base, oldName, newName);
        }
    }

    PDU* respdu = mkPDU();
    respdu->uiType = ENUM_TYPE_RENAME_REPOND;
    memcpy(respdu->caData, &ret, sizeof(bool));
    return respdu;
}

PDU *ResHandle::handle_move()
{
    const QString name = nameFromField(pdu->caData, NAME_LEN);
    const QString target = nameFromField(pdu->caData + NAME_LEN, NAME_LEN);
    const QString curPath = pathFromMsg(pdu);

    bool ret = false;
    if(checkPath(curPath) && !target.isEmpty()){
        // / 开头的是相对用户根目录，否则相对当前目录
        QString targetDir = target.startsWith('/') ? userRoot() + target : curPath + "/" + target;
        targetDir = QDir::cleanPath(targetDir);

        if(checkPath(targetDir) && QDir(targetDir).exists()){
            const QString oldPath = curPath + "/" + name;
            const QString newPath = targetDir + "/" + name;

            if(QFileInfo(oldPath).isDir()){
                ret = QDir().rename(oldPath, newPath);
                if(ret){
                    const int uid = OperateDB::getInstance().userId(userName());
                    if(uid >= 0) OperateDB::getInstance().cascadeDirRename(uid, oldPath, newPath);
                }
            } else {
                const int uid = OperateDB::getInstance().userId(userName());
                ret = uid >= 0 && OperateDB::getInstance().moveUserFile(uid, curPath, name, targetDir);
            }
        }
    }

    PDU* respdu = mkPDU();
    respdu->uiType = ENUM_TYPE_MOVE_REPOND;
    memcpy(respdu->caData, &ret, sizeof(bool));
    return respdu;
}
