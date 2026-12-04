#include "uploadtask.h"
#include "mytcpserver.h"
#include "mytcpsocket.h"
#include "operatedb.h"
#include "server.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QTimer>

namespace {

QString rootOf(const QString& user)
{
    return QDir::cleanPath(QString("%1/%2").arg(Server::getInstance().m_rootPath).arg(user));
}

QString tmpRoot()
{
    return QDir::cleanPath(QString("%1/.tmp").arg(Server::getInstance().m_rootPath));
}

QString storeRoot()
{
    return QDir::cleanPath(QString("%1/.store").arg(Server::getInstance().m_rootPath));
}

QByteArray bitsToBytes(const QBitArray& bits)
{
    QByteArray raw((bits.size() + 7) / 8, '\0');
    for(int i = 0; i < bits.size(); ++i){
        if(bits.testBit(i)) raw[i / 8] = char(raw.at(i / 8) | (1 << (i % 8)));
    }
    return raw;
}

} // namespace

UploadTaskManager& UploadTaskManager::getInstance()
{
    static UploadTaskManager instance;
    return instance;
}

UploadTaskManager::UploadTaskManager(QObject* parent) : QObject(parent)
{
    QDir().mkpath(tmpRoot());
    QDir().mkpath(storeRoot());

    // 每 60s 清理一次：超过 30 分钟没有进展的任务连临时文件一起删掉
    QTimer* timer = new QTimer(this);
    timer->setInterval(60 * 1000);
    connect(timer, &QTimer::timeout, this, &UploadTaskManager::cleanup);
    timer->start();
}

QBitArray UploadTaskManager::toBits(const QByteArray& raw, int total) const
{
    return bytesToBitmap(raw, total);
}

QString UploadTaskManager::storePathOf(const QString& hash) const
{
    // 按 hash 前两位分桶，避免单目录下文件过多
    return QString("%1/%2/%3").arg(storeRoot()).arg(hash.left(2)).arg(hash);
}

PDU* UploadTaskManager::buildCheckRespond(int result, ServerUploadTask* task) const
{
    const QByteArray bitmap = task ? bitsToBytes(task->bitmap) : QByteArray();
    PDU* respdu = mkPDU(uint(bitmap.size()));
    respdu->uiType = ENUM_TYPE_CHECK_FILE_REPOND;
    pduWriteInt(respdu->caData, result);
    pduWriteInt64(respdu->caData + 4, task ? task->uploadId : 0);
    pduWriteInt(respdu->caData + 12, task ? task->chunkSize : UPLOAD_CHUNK_SIZE);
    pduWriteInt(respdu->caData + 16, task ? task->totalChunks : 0);
    if(!bitmap.isEmpty()){
        memcpy(respdu->caMsg, bitmap.constData(), size_t(bitmap.size()));
    }
    return respdu;
}

PDU* UploadTaskManager::handleCheckFile(MyTcpSocket* socket, PDU* pdu)
{
    const QString user = socket->m_strLoginName;
    if(user.isEmpty() || pdu->uiMsgLen < 12){
        qDebug() << "CHECK_FILE 参数不足";
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }

    char caHash[SHA256_HEX_LEN + 1] = {'\0'};
    memcpy(caHash, pdu->caData, SHA256_HEX_LEN);
    const QString hash = QString::fromLatin1(caHash).trimmed().toLower();
    if(hash.size() != SHA256_HEX_LEN){
        qDebug() << "CHECK_FILE hash 非法" << hash;
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }

    const qint64 size = pduReadInt64(pdu->caMsg);
    const int pathLen = pduReadInt(pdu->caMsg + 8);
    if(size <= 0 || pathLen <= 0 || 12 + pathLen > int(pdu->uiMsgLen)){
        qDebug() << "CHECK_FILE 大小/路径长度非法" << size << pathLen;
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }

    const QString fullPath = QDir::cleanPath(QString::fromUtf8(pdu->caMsg + 12, pathLen));
    const QString userRoot = rootOf(user);
    if(!fullPath.startsWith(userRoot + "/")){
        qDebug() << "CHECK_FILE 越权路径" << fullPath;
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }

    const int slash = fullPath.lastIndexOf('/');
    const QString dir = fullPath.left(slash);
    const QString name = fullPath.mid(slash + 1);
    if(name.isEmpty() || name.toUtf8().size() > NAME_LEN){
        qDebug() << "CHECK_FILE 文件名非法" << name;
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }
    if(!QDir(dir).exists()){
        qDebug() << "CHECK_FILE 目标目录不存在" << dir;
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }

    // 1) 秒传：库里已有相同 hash，且物理文件仍在
    qint64 fileId = 0, storeSize = 0;
    QString storePath;
    int refCount = 0;
    if(OperateDB::getInstance().findFileByHash(hash, &fileId, &storePath, &storeSize, &refCount)
       && QFile::exists(storePath)){
        const int uid = OperateDB::getInstance().userId(user);
        if(uid < 0) return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
        if(OperateDB::getInstance().bindUserFile(uid, fileId, name, dir)){
            qDebug() << "秒传成功" << fullPath << "ref" << refCount + 1;
            return buildCheckRespond(CHECK_RESULT_SECOND, nullptr);
        }
        return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
    }

    // 2) 已有同内容的在传任务
    ServerUploadTask* task = nullptr;
    for(ServerUploadTask* t : m_tasks){
        if(t->hash == hash){ task = t; break; }
    }

    // 3) 内存里没有，尝试从 DB 恢复（服务端重启后续传）
    if(task == nullptr){
        DbUploadTask dbTask;
        if(OperateDB::getInstance().loadUploadTaskByHash(hash, &dbTask)){
            const QString partPath = QString("%1/%2.part").arg(tmpRoot()).arg(hash);
            if(QFile::exists(partPath)){
                task = new ServerUploadTask;
                task->uploadId = dbTask.uploadId;
                task->hash = dbTask.hash;
                task->fileSize = dbTask.size;
                task->chunkSize = dbTask.chunkSize;
                task->totalChunks = dbTask.totalChunks;
                task->bitmap = dbTask.bitmap;
                task->owner = dbTask.owner;
                task->partPath = partPath;
                task->updatedAt = QDateTime::currentMSecsSinceEpoch();
                m_tasks.insert(task->uploadId, task);
                qDebug() << "从 DB 恢复上传任务" << task->uploadId;
            } else {
                OperateDB::getInstance().removeUploadTask(dbTask.uploadId);
            }
        }
    }

    if(task != nullptr){
        if(task->fileSize != size){
            qDebug() << "CHECK_FILE 相同 hash 但大小不一致" << task->fileSize << size;
            return buildCheckRespond(CHECK_RESULT_FAILED, nullptr);
        }

        // 记录这个用户的落库位置（完成后各自生成一条 user_file）
        bool existed = false;
        for(const UploadParticipant& p : task->participants){
            if(p.user == user){ existed = true; break; }
        }
        if(!existed){
            UploadParticipant p;
            p.user = user;
            p.dir = dir;
            p.name = name;
            task->participants.append(p);
            persist(task);
        }

        if(task->owner == user){
            return buildCheckRespond(CHECK_RESULT_NEED_UPLOAD, task);   // 同一用户续传
        }
        qDebug() << "同内容已在被上传，加入共享等待" << user;
        return buildCheckRespond(CHECK_RESULT_SHARING, task);
    }

    task = new ServerUploadTask;
    task->uploadId = QDateTime::currentMSecsSinceEpoch() * 1000 + (m_tasks.size() % 1000);
    task->hash = hash;
    task->fileSize = size;
    task->chunkSize = UPLOAD_CHUNK_SIZE;
    task->totalChunks = int((size + UPLOAD_CHUNK_SIZE - 1) / UPLOAD_CHUNK_SIZE);
    task->bitmap = QBitArray(task->totalChunks);
    task->owner = user;
    task->partPath = QString("%1/%2.part").arg(tmpRoot()).arg(hash);
    task->updatedAt = QDateTime::currentMSecsSinceEpoch();

    UploadParticipant p;
    p.user = user;
    p.dir = dir;
    p.name = name;
    task->participants.append(p);

    m_tasks.insert(task->uploadId, task);
    persist(task);

    qDebug() << "新建上传任务" << task->uploadId << fullPath << size << task->totalChunks << "片";
    return buildCheckRespond(CHECK_RESULT_NEED_UPLOAD, task);
}

bool UploadTaskManager::ensurePartFile(ServerUploadTask* task)
{
    if(task->part != nullptr && task->part->isOpen()) return true;

    QDir().mkpath(tmpRoot());
    task->part = new QFile(task->partPath);
    if(!task->part->open(QIODevice::ReadWrite)){
        qDebug() << "临时文件打开失败" << task->partPath;
        delete task->part;
        task->part = nullptr;
        return false;
    }
    return true;
}

PDU* UploadTaskManager::handleChunk(MyTcpSocket* socket, PDU* pdu)
{
    const qint64 uploadId = pduReadInt64(pdu->caData);
    const int seq = pduReadInt(pdu->caData + 8);
    const qint64 offset = pduReadInt64(pdu->caData + 12);

    PDU* respdu = mkPDU();
    respdu->uiType = ENUM_TYPE_UPLOAD_CHUNK_REPOND;
    pduWriteInt(respdu->caData, seq);

    ServerUploadTask* task = m_tasks.value(uploadId, nullptr);
    if(task == nullptr){
        qDebug() << "分片找不到任务" << uploadId;
        pduWriteInt(respdu->caData + 4, 1);
        return respdu;
    }
    if(seq < 0 || seq >= task->totalChunks){
        pduWriteInt(respdu->caData + 4, 2);
        return respdu;
    }
    if(offset != qint64(seq) * task->chunkSize){
        pduWriteInt(respdu->caData + 4, 3);
        return respdu;
    }

    const qint64 expect = qMin<qint64>(task->chunkSize, task->fileSize - offset);
    if(expect != qint64(pdu->uiMsgLen)){
        qDebug() << "分片长度不符" << seq << expect << pdu->uiMsgLen;
        pduWriteInt(respdu->caData + 4, 4);
        return respdu;
    }

    if(!ensurePartFile(task)){
        pduWriteInt(respdu->caData + 4, 5);
        return respdu;
    }

    // 按偏移写入，重复上报同一片是幂等的
    if(task->part->seek(offset) && task->part->write(pdu->caMsg, pdu->uiMsgLen) == pdu->uiMsgLen){
        task->part->flush();
        if(!task->bitmap.testBit(seq)){
            task->bitmap.setBit(seq);
        }
        pduWriteInt(respdu->caData + 4, 0);
    } else {
        qDebug() << "分片写盘失败" << seq << task->part->errorString();
        pduWriteInt(respdu->caData + 4, 5);
        return respdu;
    }

    task->updatedAt = QDateTime::currentMSecsSinceEpoch();

    qint64 done = 0;
    for(int i = 0; i < task->totalChunks; ++i){
        if(task->bitmap.testBit(i)){
            done += (i == task->totalChunks - 1) ? (task->fileSize - qint64(i) * task->chunkSize)
                                                 : task->chunkSize;
        }
    }
    const int percent = int(done * 100 / task->fileSize);

    if(percent / 10 != task->lastPercent / 10){
        task->lastPercent = percent;
        broadcastProgress(task, percent, false);
        persist(task);
    }

    if(done >= task->fileSize){
        int result = 0;
        QString error;
        if(finalize(task, &result, &error)){
            if(result == 1){
                pduWriteInt(respdu->caData + 4, 0);
                respdu->uiType = ENUM_TYPE_UPLOAD_CHUNK_REPOND;

                // 通知发起者：整份文件已校验并落库
                PDU* donePdu = mkPDU();
                donePdu->uiType = ENUM_TYPE_UPLOAD_DONE_REPOND;
                pduWriteInt(donePdu->caData, 1);
                MyTcpServer::getInstance().sendTo(socket->m_strLoginName, donePdu);

                broadcastProgress(task, 100, true);
                dropTask(task, false);
                return respdu;
            }
        }
        qDebug() << "上传收尾失败" << error;
        PDU* donePdu = mkPDU();
        donePdu->uiType = ENUM_TYPE_UPLOAD_DONE_REPOND;
        pduWriteInt(donePdu->caData, 0);
        MyTcpServer::getInstance().sendTo(socket->m_strLoginName, donePdu);
        dropTask(task, true);
        pduWriteInt(respdu->caData + 4, 6);
        return respdu;
    }

    return respdu;
}

PDU* UploadTaskManager::handleCancel(MyTcpSocket* socket, PDU* pdu)
{
    const qint64 uploadId = pduReadInt64(pdu->caData);
    ServerUploadTask* task = m_tasks.value(uploadId, nullptr);
    if(task == nullptr) return nullptr;

    const QString user = socket->m_strLoginName;

    // 发起者取消：把任务移交给还有会话在线的参与者，没人接就清理
    if(task->owner == user){
        QString nextOwner;
        for(const UploadParticipant& p : task->participants){
            if(p.user == user) continue;
            if(MyTcpServer::getInstance().findSocket(p.user) != nullptr){
                nextOwner = p.user;
                break;
            }
        }
        if(nextOwner.isEmpty()){
            qDebug() << "上传取消，清理任务" << uploadId;
            dropTask(task, true);
        } else {
            task->owner = nextOwner;
            persist(task);
            PDU* forward = mkPDU(uint(bitsToBytes(task->bitmap).size()));
            forward->uiType = ENUM_TYPE_UPLOAD_TAKEOVER_FORWARD;
            pduWriteInt64(forward->caData, task->uploadId);
            pduWriteInt(forward->caData + 8, task->chunkSize);
            pduWriteInt(forward->caData + 12, task->totalChunks);
            pduWriteInt64(forward->caData + 16, task->fileSize);
            const QByteArray bitmap = bitsToBytes(task->bitmap);
            memcpy(forward->caMsg, bitmap.constData(), size_t(bitmap.size()));
            MyTcpServer::getInstance().sendTo(nextOwner, forward);
            qDebug() << "上传任务移交" << uploadId << "->" << nextOwner;
        }
        return nullptr;
    }

    // 观察者取消：只把自己从参与者里摘掉
    for(int i = 0; i < task->participants.size(); ++i){
        if(task->participants[i].user == user){
            task->participants.removeAt(i);
            break;
        }
    }
    persist(task);
    return nullptr;
}

bool UploadTaskManager::finalize(ServerUploadTask* task, int* result, QString* error)
{
    *result = 0;

    if(task->part != nullptr){
        task->part->flush();
        task->part->close();
        delete task->part;
        task->part = nullptr;
    }

    // 落库前重算一遍 SHA-256，防止客户端上报的 hash 与内容不一致
    QFile part(task->partPath);
    if(!part.open(QIODevice::ReadOnly)){
        *error = "临时文件无法读取";
        return false;
    }
    QCryptographicHash sha(QCryptographicHash::Sha256);
    QByteArray buf(1024 * 1024, Qt::Uninitialized);
    while(true){
        const qint64 n = part.read(buf.data(), buf.size());
        if(n < 0){ *error = "临时文件读取失败"; part.close(); return false; }
        if(n == 0) break;
        sha.addData(buf.constData(), int(n));
    }
    part.close();

    const QString actual = QString::fromLatin1(sha.result().toHex());
    if(actual != task->hash){
        *error = QString("hash 校验不一致：期望 %1 实际 %2").arg(task->hash, actual);
        return false;
    }

    const QString target = storePathOf(task->hash);
    QDir().mkpath(QFileInfo(target).absolutePath());
    if(QFile::exists(target)){
        QFile::remove(task->partPath);
    } else if(!QFile::rename(task->partPath, target)){
        *error = "临时文件归档失败";
        return false;
    }

    qint64 fileId = 0;
    if(!OperateDB::getInstance().findFileByHash(task->hash, &fileId, nullptr, nullptr, nullptr)){
        fileId = OperateDB::getInstance().insertFile(task->hash, task->fileSize, target);
        if(fileId < 0){
            *error = "文件表写入失败";
            return false;
        }
    }

    // 每个参与者各自生成一条 user_file，物理文件只有一份
    int bound = 0;
    for(const UploadParticipant& p : task->participants){
        const int uid = OperateDB::getInstance().userId(p.user);
        if(uid < 0) continue;
        if(OperateDB::getInstance().bindUserFile(uid, fileId, p.name, p.dir)){
            ++bound;
        } else {
            qDebug() << "user_file 写入失败" << p.user << p.name;
        }
    }
    if(bound == 0){
        *error = "user_file 写入失败，没有任何用户能看到这个文件";
        return false;
    }

    OperateDB::getInstance().finishUploadTask(task->uploadId);
    *result = 1;
    qDebug() << "上传完成并落库" << task->hash << "参与者" << task->participants.size();
    return true;
}

void UploadTaskManager::persist(ServerUploadTask* task)
{
    DbUploadTask row;
    row.uploadId = task->uploadId;
    row.hash = task->hash;
    row.size = task->fileSize;
    row.chunkSize = task->chunkSize;
    row.totalChunks = task->totalChunks;
    row.bitmap = task->bitmap;
    row.owner = task->owner;
    QStringList users;
    for(const UploadParticipant& p : task->participants) users.append(p.user);
    row.participants = users.join(',');
    row.status = 0;
    if(!task->participants.isEmpty()){
        row.name = task->participants.first().name;
        row.dir = task->participants.first().dir;
    }
    OperateDB::getInstance().saveUploadTask(row);
}

void UploadTaskManager::broadcastProgress(ServerUploadTask* task, int percent, bool finished)
{
    for(const UploadParticipant& p : task->participants){
        if(p.user == task->owner) continue;      // 发起者自己算进度，不用再推
        if(MyTcpServer::getInstance().findSocket(p.user) == nullptr) continue;

        PDU* pdu = mkPDU();
        pdu->uiType = ENUM_TYPE_UPLOAD_PROGRESS_FORWARD;
        pduWriteInt64(pdu->caData, task->uploadId);
        pduWriteInt(pdu->caData + 8, percent);
        pduWriteInt(pdu->caData + 12, finished ? 1 : 0);
        MyTcpServer::getInstance().sendTo(p.user, pdu);
    }
}

void UploadTaskManager::dropTask(ServerUploadTask* task, bool removePartFile)
{
    if(task->part != nullptr){
        task->part->close();
        delete task->part;
        task->part = nullptr;
    }
    if(removePartFile) QFile::remove(task->partPath);
    OperateDB::getInstance().removeUploadTask(task->uploadId);
    m_tasks.remove(task->uploadId);
    delete task;
}

void UploadTaskManager::onSocketClosed(const QString& user)
{
    if(user.isEmpty()) return;

    QList<ServerUploadTask*> owned;
    for(ServerUploadTask* task : m_tasks){
        if(task->owner == user) owned.append(task);
    }

    for(ServerUploadTask* task : owned){
        QString nextOwner;
        for(const UploadParticipant& p : task->participants){
            if(p.user == user) continue;
            if(MyTcpServer::getInstance().findSocket(p.user) != nullptr){
                nextOwner = p.user;
                break;
            }
        }
        if(nextOwner.isEmpty()){
            persist(task);      // 位图已落库，等任何一端重新发起同内容上传时续传
            qDebug() << "上传发起者离线，任务挂起" << task->uploadId;
            continue;
        }

        task->owner = nextOwner;
        persist(task);

        PDU* forward = mkPDU(uint(bitsToBytes(task->bitmap).size()));
        forward->uiType = ENUM_TYPE_UPLOAD_TAKEOVER_FORWARD;
        pduWriteInt64(forward->caData, task->uploadId);
        pduWriteInt(forward->caData + 8, task->chunkSize);
        pduWriteInt(forward->caData + 12, task->totalChunks);
        pduWriteInt64(forward->caData + 16, task->fileSize);
        const QByteArray bitmap = bitsToBytes(task->bitmap);
        memcpy(forward->caMsg, bitmap.constData(), size_t(bitmap.size()));
        MyTcpServer::getInstance().sendTo(nextOwner, forward);
        qDebug() << "发起者离线，任务移交给" << nextOwner << task->uploadId;
    }
}

void UploadTaskManager::cleanup()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<ServerUploadTask*> idle;
    for(ServerUploadTask* task : m_tasks){
        if(now - task->updatedAt > 30 * 60 * 1000) idle.append(task);
    }
    for(ServerUploadTask* task : idle){
        qDebug() << "清理超时上传任务" << task->uploadId;
        dropTask(task, true);
    }
    OperateDB::getInstance().cleanupUploadTasks(24);
}
