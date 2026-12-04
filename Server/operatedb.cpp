#include "operatedb.h"
#include <QSqlDatabase>
#include <QDebug>
#include <QSqlError>
#include <QSqlQuery>
#include <QDateTime>
#include <QVariant>
#include <QByteArray>

/* ------------------------ 位图与字节互转 ------------------------ */
/* 服务端与客户端使用同一套编码：按位从低到高、每字节 8 个分片 */

QByteArray bitmapToBytes(const QBitArray &bitmap)
{
    const int total = bitmap.size();
    QByteArray bytes((total + 7) / 8, '\0');
    for(int i = 0; i < total; ++i){
        if(bitmap.testBit(i)){
            bytes[i / 8] = char(bytes.at(i / 8) | (1 << (i % 8)));
        }
    }
    return bytes;
}

QBitArray bytesToBitmap(const QByteArray &bytes, int totalChunks)
{
    QBitArray bitmap(totalChunks);
    for(int i = 0; i < totalChunks; ++i){
        const int index = i / 8;
        if(index >= bytes.size()) break;
        if(bytes.at(index) & (1 << (i % 8))) bitmap.setBit(i);
    }
    return bitmap;
}

/* ------------------------ 连接与建表 ------------------------ */

OperateDB &OperateDB::getInstance()
{
    static OperateDB instance;
    return instance;
}

void OperateDB::connectSQL()
{
    m_db.setHostName("localhost");
    m_db.setPort(3307);
    m_db.setUserName("root");
    m_db.setPassword("123456");
    m_db.setDatabaseName("mydb1011");
    if(m_db.open()) {
        qDebug() <<"数据库连接成功";
        if(!ensureSchema()){
            qDebug() << "建表/校验表结构失败";
        }
    }
    else {
        // 打印完整错误信息（错误类型+文本）
                qDebug() << "数据库连接失败：";
                qDebug() << "错误类型：" << m_db.lastError().type();
                qDebug() << "错误文本：" << m_db.lastError().text();
                qDebug() << "驱动是否可用：" << QSqlDatabase::isDriverAvailable("QMYSQL");
    }
}

bool OperateDB::ensureSchema()
{
    const QStringList ddl = {
        R"(create table if not exists user_info(
             id int primary key auto_increment,
             name varchar(32) not null unique,
             pwd varchar(32) not null,
             online tinyint not null default 0
           ) engine=InnoDB default charset=utf8mb4)",

        R"(create table if not exists friend(
             user_id int not null,
             friend_id int not null,
             primary key(user_id, friend_id)
           ) engine=InnoDB default charset=utf8mb4)",

        // 物理文件表：一份内容一条记录，hash 唯一
        R"(create table if not exists file(
             id bigint primary key auto_increment,
             hash char(64) not null unique,
             size bigint not null,
             ref_count int not null default 0,
             store_path varchar(255) not null,
             created_at datetime not null
           ) engine=InnoDB default charset=utf8mb4)",

        // 用户看到的文件条目：多对一指向 file
        // 不去建 (user_id,dir,name) 的唯一索引：utf8mb4 下超过 InnoDB 767 字节的索引长度上限，
        // 唯一性由 bindUserFile 先查后写保证。
        R"(create table if not exists user_file(
             id bigint primary key auto_increment,
             user_id int not null,
             file_id bigint not null,
             name varchar(255) not null,
             dir varchar(512) not null,
             key idx_user(user_id),
             key idx_file(file_id)
           ) engine=InnoDB default charset=utf8mb4)",

        // 上传任务：位图持久化，服务端重启后仍可续传
        R"(create table if not exists upload_task(
             upload_id bigint primary key,
             hash char(64) not null,
             size bigint not null,
             chunk_size int not null,
             total_chunks int not null,
             bitmap mediumblob,
             owner varchar(32),
             participants varchar(1024),
             name varchar(255),
             dir varchar(512),
             status tinyint not null default 0,
             updated_at datetime not null,
             key idx_hash(hash)
           ) engine=InnoDB default charset=utf8mb4)"
    };

    for(const QString& sql : ddl){
        QSqlQuery q(m_db);
        if(!q.exec(sql)){
            qDebug() << "建表失败:" << sql.left(60) << q.lastError().text();
            return false;
        }
    }
    return true;
}

OperateDB::~OperateDB()
{
    m_db.close();
}

/* ------------------------ 用户 ------------------------ */

bool OperateDB::handleRegist(const char *caName, const char *caPwd)
{
    if(caName==NULL || caPwd==NULL) return false;
    QSqlQuery q(m_db);
    q.prepare("select id from user_info where name=?");
    q.addBindValue(QString::fromUtf8(caName));
    if(!q.exec() || q.next()){          // 执行失败或用户名已存在
        return false;
    }
    q.prepare("insert into user_info(name,pwd,online) values(?,?,0)");
    q.addBindValue(QString::fromUtf8(caName));
    q.addBindValue(QString::fromUtf8(caPwd));
    return q.exec();
}

bool OperateDB::handleLogin(const char *caName, const char *caPwd)
{
    if(caName ==nullptr || caPwd ==nullptr) return false;
    QSqlQuery q(m_db);
    q.prepare("select id from user_info where name=? and pwd=?");
    q.addBindValue(QString::fromUtf8(caName));
    q.addBindValue(QString::fromUtf8(caPwd));
    if(!q.exec() || !q.next()) return false;

    q.prepare("update user_info set online=1 where name=? and pwd=?");
    q.addBindValue(QString::fromUtf8(caName));
    q.addBindValue(QString::fromUtf8(caPwd));
    return q.exec();
}

void OperateDB::handleOffline(const char *caName)
{
    if(caName ==nullptr) return ;
    QSqlQuery q(m_db);
    q.prepare("update user_info set online=0 where name=?");
    q.addBindValue(QString::fromUtf8(caName));
    if(!q.exec()){
        qDebug() << "handleOffline 失败" << q.lastError().text();
    }
}

int OperateDB::handleFindUser(const char *caName)
{
    if(caName ==nullptr) return -1;
    QSqlQuery q(m_db);
    q.prepare("select online from user_info where name=?");
    q.addBindValue(QString::fromUtf8(caName));
    if(!q.exec()) return -1;
    if(q.next()) return q.value(0).toInt();   // 用户存在返回在线状态
    return 2;                                 // 用户不存在
}

QStringList OperateDB::handleOnlineUser()
{
    QSqlQuery q(m_db);
    q.exec("select name from user_info where online=1");
    QStringList resList;
    while(q.next()){
        resList.append(q.value(0).toString());
    }
    return resList;
}

int OperateDB::userId(const QString &name)
{
    QSqlQuery q(m_db);
    q.prepare("select id from user_info where name=?");
    q.addBindValue(name);
    if(!q.exec() || !q.next()) return -1;
    return q.value(0).toInt();
}

bool OperateDB::isOnline(const QString &name)
{
    QSqlQuery q(m_db);
    q.prepare("select online from user_info where name=?");
    q.addBindValue(name);
    if(!q.exec() || !q.next()) return false;
    return q.value(0).toInt() == 1;
}

/* ------------------------ 好友 ------------------------ */

int OperateDB::handleAddFriend(const char *caCurName, const char *caTarName)
{
    if(caCurName ==nullptr || caTarName ==nullptr) return -1;
    QSqlQuery q(m_db);
    q.prepare(R"(select 1 from friend where
                 (user_id=(select id from user_info where name=?) and friend_id=(select id from user_info where name=?))
                 or
                 (user_id=(select id from user_info where name=?) and friend_id=(select id from user_info where name=?)))");
    q.addBindValue(QString::fromUtf8(caCurName));
    q.addBindValue(QString::fromUtf8(caTarName));
    q.addBindValue(QString::fromUtf8(caTarName));
    q.addBindValue(QString::fromUtf8(caCurName));
    if(q.exec() && q.next()) return -2;      // 已经是好友

    q.prepare("select online from user_info where name=?");
    q.addBindValue(QString::fromUtf8(caTarName));
    if(q.exec() && q.next()) return q.value(0).toInt();   // 0 离线 1 在线
    return -1;
}

bool OperateDB::handleAddFriendAgree(const char *caCurName, const char *caTarName)
{
    if(caCurName ==nullptr || caTarName ==nullptr) return false;
    QSqlQuery q(m_db);
    q.prepare(R"(insert into friend(user_id,friend_id)
                 select u1.id,u2.id from user_info u1,user_info u2
                 where u1.name=? and u2.name=?)");
    q.addBindValue(QString::fromUtf8(caCurName));   // 发起方（被请求者已同意）
    q.addBindValue(QString::fromUtf8(caTarName));
    return q.exec();
}

QStringList OperateDB::handleFlushFriend(const char *caCurName)
{
    QStringList res;
    QSqlQuery q(m_db);
    q.prepare(R"(select name from user_info where id in
                 ( select friend_id from friend where user_id=(select id from user_info where name=?)
                   union
                   select user_id from friend where friend_id=(select id from user_info where name=?)) and online=1)");
    q.addBindValue(QString::fromUtf8(caCurName));
    q.addBindValue(QString::fromUtf8(caCurName));
    if(!q.exec()){
        qDebug() << "handleFlushFriend 失败" << q.lastError().text();
        return res;
    }
    while(q.next()){
        res.append(q.value(0).toString());
    }
    return res;
}

bool OperateDB::handleDeleteFriend(const char *caCurName, const char *caTarName)
{
    if(caCurName ==nullptr || caTarName ==nullptr) return false;
    QSqlQuery q(m_db);
    q.prepare(R"(delete from friend where
                 (user_id=(select id from user_info where name=?) and friend_id=(select id from user_info where name=?))
                 or
                 (user_id=(select id from user_info where name=?) and friend_id=(select id from user_info where name=?)))");
    q.addBindValue(QString::fromUtf8(caCurName));
    q.addBindValue(QString::fromUtf8(caTarName));
    q.addBindValue(QString::fromUtf8(caTarName));
    q.addBindValue(QString::fromUtf8(caCurName));
    return q.exec();
}

/* ------------------------ 文件（内容寻址） ------------------------ */

bool OperateDB::findFileByHash(const QString &hash, qint64 *fileId, QString *storePath, qint64 *size, int *refCount)
{
    QSqlQuery q(m_db);
    q.prepare("select id,store_path,size,ref_count from file where hash=?");
    q.addBindValue(hash);
    if(!q.exec() || !q.next()) return false;
    if(fileId) *fileId = q.value(0).toLongLong();
    if(storePath) *storePath = q.value(1).toString();
    if(size) *size = q.value(2).toLongLong();
    if(refCount) *refCount = q.value(3).toInt();
    return true;
}

qint64 OperateDB::insertFile(const QString &hash, qint64 size, const QString &storePath)
{
    QSqlQuery q(m_db);
    q.prepare("insert into file(hash,size,ref_count,store_path,created_at) values(?,?,0,?,?)");
    q.addBindValue(hash);
    q.addBindValue(size);
    q.addBindValue(storePath);
    q.addBindValue(QDateTime::currentDateTime());
    if(!q.exec()){
        qDebug() << "insertFile 失败" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toLongLong();
}

bool OperateDB::bindUserFile(int userId, qint64 fileId, const QString &name, const QString &dir)
{
    QSqlQuery q(m_db);
    q.prepare("select id,file_id from user_file where user_id=? and dir=? and name=?");
    q.addBindValue(userId);
    q.addBindValue(dir);
    q.addBindValue(name);
    if(!q.exec()){
        qDebug() << "bindUserFile 查询失败" << q.lastError().text();
        return false;
    }

    if(q.next()){
        // 同一路径重复上传：内容不同才改指向，引用计数同步搬移
        const qint64 oldFileId = q.value(1).toLongLong();
        if(oldFileId == fileId) return true;

        const qint64 rowId = q.value(0).toLongLong();
        QSqlQuery update(m_db);
        update.prepare("update user_file set file_id=? where id=?");
        update.addBindValue(fileId);
        update.addBindValue(rowId);
        if(!update.exec()) return false;

        touchRefCount(oldFileId, -1, nullptr, nullptr);
        return touchRefCount(fileId, +1, nullptr, nullptr);
    }

    q.prepare("insert into user_file(user_id,file_id,name,dir) values(?,?,?,?)");
    q.addBindValue(userId);
    q.addBindValue(fileId);
    q.addBindValue(name);
    q.addBindValue(dir);
    if(!q.exec()){
        qDebug() << "bindUserFile 插入失败" << q.lastError().text();
        return false;
    }
    return touchRefCount(fileId, +1, nullptr, nullptr);
}

bool OperateDB::touchRefCount(qint64 fileId, int delta, QString *storePath, int *refCount)
{
    QSqlQuery q(m_db);
    q.prepare("update file set ref_count=ref_count+? where id=?");
    q.addBindValue(delta);
    q.addBindValue(fileId);
    if(!q.exec()) return false;

    q.prepare("select ref_count,store_path from file where id=?");
    q.addBindValue(fileId);
    if(!q.exec() || !q.next()) return false;
    if(refCount) *refCount = q.value(0).toInt();
    if(storePath) *storePath = q.value(1).toString();
    return true;
}

QList<DbFileEntry> OperateDB::listUserFiles(int userId, const QString &dir)
{
    QList<DbFileEntry> res;
    QSqlQuery q(m_db);
    q.prepare("select name from user_file where user_id=? and dir=? order by name");
    q.addBindValue(userId);
    q.addBindValue(dir);
    if(!q.exec()){
        qDebug() << "listUserFiles 失败" << q.lastError().text();
        return res;
    }
    while(q.next()){
        DbFileEntry entry;
        entry.name = q.value(0).toString();
        entry.type = 1;
        res.append(entry);
    }
    return res;
}

bool OperateDB::findUserFile(int userId, const QString &dir, const QString &name, qint64 *fileId)
{
    QSqlQuery q(m_db);
    q.prepare("select file_id from user_file where user_id=? and dir=? and name=?");
    q.addBindValue(userId);
    q.addBindValue(dir);
    q.addBindValue(name);
    if(!q.exec() || !q.next()) return false;
    if(fileId) *fileId = q.value(0).toLongLong();
    return true;
}

bool OperateDB::removeUserFile(int userId, const QString &dir, const QString &name, qint64 *fileId, QString *storePath, int *refCount)
{
    QSqlQuery q(m_db);
    q.prepare("select file_id from user_file where user_id=? and dir=? and name=?");
    q.addBindValue(userId);
    q.addBindValue(dir);
    q.addBindValue(name);
    if(!q.exec() || !q.next()) return false;

    const qint64 fid = q.value(0).toLongLong();
    if(fileId) *fileId = fid;

    q.prepare("delete from user_file where user_id=? and dir=? and name=?");
    q.addBindValue(userId);
    q.addBindValue(dir);
    q.addBindValue(name);
    if(!q.exec()){
        qDebug() << "removeUserFile 失败" << q.lastError().text();
        return false;
    }
    return touchRefCount(fid, -1, storePath, refCount);
}

bool OperateDB::renameUserFile(int userId, const QString &dir, const QString &oldName, const QString &newName)
{
    QSqlQuery q(m_db);
    q.prepare("update user_file set name=? where user_id=? and dir=? and name=?");
    q.addBindValue(newName);
    q.addBindValue(userId);
    q.addBindValue(dir);
    q.addBindValue(oldName);
    if(!q.exec()) return false;
    return q.numRowsAffected() > 0;
}

bool OperateDB::moveUserFile(int userId, const QString &oldDir, const QString &name, const QString &newDir)
{
    QSqlQuery q(m_db);
    q.prepare("update user_file set dir=? where user_id=? and dir=? and name=?");
    q.addBindValue(newDir);
    q.addBindValue(userId);
    q.addBindValue(oldDir);
    q.addBindValue(name);
    if(!q.exec()) return false;
    if(q.numRowsAffected() > 0) return true;

    // 没有命中文件记录，按目录处理：把旧目录下所有条目的 dir 前缀换掉
    return cascadeDirRename(userId,
                            QString("%1/%2").arg(oldDir).arg(name),
                            QString("%1/%2").arg(newDir).arg(name));
}

bool OperateDB::cascadeDirRename(int userId, const QString &oldPath, const QString &newPath)
{
    QSqlQuery q(m_db);
    q.prepare("update user_file set dir=concat(?, substring(dir, char_length(?)+1)) "
              "where user_id=? and (dir=? or dir like ?)");
    q.addBindValue(newPath);
    q.addBindValue(oldPath);
    q.addBindValue(userId);
    q.addBindValue(oldPath);
    q.addBindValue(oldPath + "/%");
    if(!q.exec()){
        qDebug() << "cascadeDirRename 失败" << q.lastError().text();
        return false;
    }
    return true;
}

bool OperateDB::removeFilesUnderDir(int userId, const QString &dirPath)
{
    QSqlQuery q(m_db);
    q.prepare("select file_id from user_file where user_id=? and (dir=? or dir like ?)");
    q.addBindValue(userId);
    q.addBindValue(dirPath);
    q.addBindValue(dirPath + "/%");
    if(!q.exec()) return false;

    QList<qint64> fileIds;
    while(q.next()) fileIds.append(q.value(0).toLongLong());

    q.prepare("delete from user_file where user_id=? and (dir=? or dir like ?)");
    q.addBindValue(userId);
    q.addBindValue(dirPath);
    q.addBindValue(dirPath + "/%");
    if(!q.exec()) return false;

    for(qint64 fid : fileIds){
        touchRefCount(fid, -1, nullptr, nullptr);
    }
    return true;
}

bool OperateDB::deleteAllUserFiles(int userId)
{
    QSqlQuery q(m_db);
    q.prepare("select file_id from user_file where user_id=?");
    q.addBindValue(userId);
    if(!q.exec()) return false;
    QList<qint64> fileIds;
    while(q.next()) fileIds.append(q.value(0).toLongLong());

    q.prepare("delete from user_file where user_id=?");
    q.addBindValue(userId);
    if(!q.exec()) return false;

    for(qint64 fid : fileIds){
        touchRefCount(fid, -1, nullptr, nullptr);
    }
    return true;
}

/* ------------------------ 上传任务 ------------------------ */

bool OperateDB::saveUploadTask(const DbUploadTask &task)
{
    QSqlQuery q(m_db);
    q.prepare("replace into upload_task(upload_id,hash,size,chunk_size,total_chunks,bitmap,owner,participants,name,dir,status,updated_at) "
              "values(?,?,?,?,?,?,?,?,?,?,?,?)");
    q.addBindValue(task.uploadId);
    q.addBindValue(task.hash);
    q.addBindValue(task.size);
    q.addBindValue(task.chunkSize);
    q.addBindValue(task.totalChunks);
    q.addBindValue(bitmapToBytes(task.bitmap));
    q.addBindValue(task.owner);
    q.addBindValue(task.participants);
    q.addBindValue(task.name);
    q.addBindValue(task.dir);
    q.addBindValue(task.status);
    q.addBindValue(QDateTime::currentDateTime());
    if(!q.exec()){
        qDebug() << "saveUploadTask 失败" << q.lastError().text();
        return false;
    }
    return true;
}

bool OperateDB::loadUploadTaskByHash(const QString &hash, DbUploadTask *task)
{
    QSqlQuery q(m_db);
    q.prepare("select upload_id,hash,size,chunk_size,total_chunks,bitmap,owner,participants,name,dir,status "
              "from upload_task where hash=? and status=0 order by updated_at desc limit 1");
    q.addBindValue(hash);
    if(!q.exec() || !q.next()) return false;

    task->uploadId = q.value(0).toLongLong();
    task->hash = q.value(1).toString();
    task->size = q.value(2).toLongLong();
    task->chunkSize = q.value(3).toInt();
    task->totalChunks = q.value(4).toInt();
    task->bitmap = bytesToBitmap(q.value(5).toByteArray(), task->totalChunks);
    task->owner = q.value(6).toString();
    task->participants = q.value(7).toString();
    task->name = q.value(8).toString();
    task->dir = q.value(9).toString();
    task->status = q.value(10).toInt();
    return true;
}

bool OperateDB::loadUploadTask(qint64 uploadId, DbUploadTask *task)
{
    QSqlQuery q(m_db);
    q.prepare("select upload_id,hash,size,chunk_size,total_chunks,bitmap,owner,participants,name,dir,status "
              "from upload_task where upload_id=?");
    q.addBindValue(uploadId);
    if(!q.exec() || !q.next()) return false;

    task->uploadId = q.value(0).toLongLong();
    task->hash = q.value(1).toString();
    task->size = q.value(2).toLongLong();
    task->chunkSize = q.value(3).toInt();
    task->totalChunks = q.value(4).toInt();
    task->bitmap = bytesToBitmap(q.value(5).toByteArray(), task->totalChunks);
    task->owner = q.value(6).toString();
    task->participants = q.value(7).toString();
    task->name = q.value(8).toString();
    task->dir = q.value(9).toString();
    task->status = q.value(10).toInt();
    return true;
}

bool OperateDB::updateUploadTask(qint64 uploadId, const QBitArray &bitmap, const QString &owner, const QString &participants)
{
    QSqlQuery q(m_db);
    q.prepare("update upload_task set bitmap=?,owner=?,participants=?,updated_at=? where upload_id=?");
    q.addBindValue(bitmapToBytes(bitmap));
    q.addBindValue(owner);
    q.addBindValue(participants);
    q.addBindValue(QDateTime::currentDateTime());
    q.addBindValue(uploadId);
    return q.exec();
}

bool OperateDB::finishUploadTask(qint64 uploadId)
{
    QSqlQuery q(m_db);
    q.prepare("update upload_task set status=1,updated_at=? where upload_id=?");
    q.addBindValue(QDateTime::currentDateTime());
    q.addBindValue(uploadId);
    return q.exec();
}

bool OperateDB::removeUploadTask(qint64 uploadId)
{
    QSqlQuery q(m_db);
    q.prepare("delete from upload_task where upload_id=?");
    q.addBindValue(uploadId);
    return q.exec();
}

int OperateDB::cleanupUploadTasks(int hours)
{
    QSqlQuery q(m_db);
    q.prepare("delete from upload_task where status<>0 or updated_at < date_sub(now(), interval ? hour)");
    q.addBindValue(hours);
    if(!q.exec()) return 0;
    return q.numRowsAffected();
}


OperateDB::OperateDB(QObject *parent) : QObject(parent)
{
    m_db = QSqlDatabase::addDatabase("QMYSQL");
}
