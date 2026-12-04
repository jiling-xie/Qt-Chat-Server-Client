#ifndef OPERATEDB_H
#define OPERATEDB_H

#include <QObject>
#include <QSqlDatabase>
#include <QStringList>
#include <QList>
#include <QBitArray>

/* 用户文件列表里的一条（目录来自 QDir，文件来自 user_file 表） */
struct DbFileEntry
{
    QString name;
    int type = 1;          // 0 目录 / 1 文件
};

/* upload_task 表的一行，用于断点续传与服务端重启后的恢复 */
struct DbUploadTask
{
    qint64 uploadId = 0;
    QString hash;
    qint64 size = 0;
    int chunkSize = 0;
    int totalChunks = 0;
    QBitArray bitmap;
    QString owner;
    QString participants;  // 逗号分隔的用户名
    int status = 0;        // 0 上传中 / 1 已完成 / 2 已取消
    QString name;          // 原始文件名
    QString dir;           // 目标目录（服务端绝对路径）
};

QByteArray bitmapToBytes(const QBitArray& bitmap);
QBitArray bytesToBitmap(const QByteArray& bytes, int totalChunks);

class OperateDB : public QObject
{
    Q_OBJECT
public:

    static OperateDB& getInstance();
    void connectSQL();
    bool ensureSchema();
    ~OperateDB();

    // 用户
    bool handleRegist(const char* caName,const char* caPwd);
    bool handleLogin(const char* caName,const char* caPwd);
    void handleOffline(const char* caName);
    int handleFindUser(const char* caName);
    QStringList handleOnlineUser();
    int userId(const QString& name);
    bool isOnline(const QString& name);

    // 好友
    int handleAddFriend(const char* caCurName,const char* caTarName);
    bool handleAddFriendAgree(const char* caCurName,const char* caTarName);
    QStringList handleFlushFriend(const char* caCurName);
    bool handleDeleteFriend(const char* caCurName,const char* caTarName);

    // 文件（内容寻址，一份物理文件多条用户记录）
    bool findFileByHash(const QString& hash, qint64* fileId, QString* storePath, qint64* size, int* refCount);
    qint64 insertFile(const QString& hash, qint64 size, const QString& storePath);
    bool bindUserFile(int userId, qint64 fileId, const QString& name, const QString& dir);
    bool touchRefCount(qint64 fileId, int delta, QString* storePath, int* refCount);
    QList<DbFileEntry> listUserFiles(int userId, const QString& dir);
    bool findUserFile(int userId, const QString& dir, const QString& name, qint64* fileId);
    bool removeUserFile(int userId, const QString& dir, const QString& name, qint64* fileId, QString* storePath, int* refCount);
    bool renameUserFile(int userId, const QString& dir, const QString& oldName, const QString& newName);
    bool moveUserFile(int userId, const QString& oldDir, const QString& name, const QString& newDir);
    bool cascadeDirRename(int userId, const QString& oldPath, const QString& newPath);
    bool removeFilesUnderDir(int userId, const QString& dirPath);
    bool deleteAllUserFiles(int userId);

    // 上传任务（持久化，支持服务端重启后继续）
    bool saveUploadTask(const DbUploadTask& task);
    bool loadUploadTaskByHash(const QString& hash, DbUploadTask* task);
    bool loadUploadTask(qint64 uploadId, DbUploadTask* task);
    bool updateUploadTask(qint64 uploadId, const QBitArray& bitmap, const QString& owner, const QString& participants);
    bool finishUploadTask(qint64 uploadId);
    bool removeUploadTask(qint64 uploadId);
    int cleanupUploadTasks(int hours);

private:
    explicit OperateDB(QObject *parent = nullptr);
    OperateDB(const OperateDB& instance) = delete;
    OperateDB& operator=(const OperateDB&)=delete;
    QSqlDatabase m_db;
signals:

};

#endif // OPERATEDB_H
