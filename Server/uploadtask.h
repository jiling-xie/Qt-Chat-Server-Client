#ifndef UPLOADTASK_H
#define UPLOADTASK_H

#include "protocol.h"

#include <QObject>
#include <QHash>
#include <QBitArray>
#include <QString>
#include <QList>
#include <QFile>

class MyTcpSocket;

/* 参与同一个上传任务的一个用户：完成时各自在自己的目录里生成一条文件记录 */
struct UploadParticipant
{
    QString user;
    QString dir;
    QString name;
};

/* 服务端上传任务：同一份内容（hash）的所有会话共享同一个 .part 文件 */
struct ServerUploadTask
{
    qint64  uploadId = 0;
    QString hash;
    qint64  fileSize = 0;
    int     chunkSize = 0;
    int     totalChunks = 0;
    QBitArray bitmap;

    QString owner;              // 当前负责上传的会话（掉线后会被移交）
    QList<UploadParticipant> participants;

    QString partPath;           // filesys/.tmp/<hash>.part
    QFile*  part = nullptr;

    qint64  updatedAt = 0;
    int     lastPercent = 0;
};

/*
 * 上传任务管理器：秒传判定、分片落盘、断点续传位图、同内容共享、掉线移交。
 * 所有方法都在主线程（事件循环）里被调用。
 */
class UploadTaskManager : public QObject
{
    Q_OBJECT
public:
    static UploadTaskManager& getInstance();

    PDU* handleCheckFile(MyTcpSocket* socket, PDU* pdu);
    PDU* handleChunk(MyTcpSocket* socket, PDU* pdu);
    PDU* handleCancel(MyTcpSocket* socket, PDU* pdu);
    void onSocketClosed(const QString& user);
    void cleanup();

private:
    explicit UploadTaskManager(QObject* parent = nullptr);
    UploadTaskManager(const UploadTaskManager&) = delete;
    UploadTaskManager& operator=(const UploadTaskManager&) = delete;

    ServerUploadTask* createTask(const QString& hash, qint64 size, const QString& dir, const QString& name);
    bool ensurePartFile(ServerUploadTask* task);
    QBitArray toBits(const QByteArray& raw, int total) const;
    PDU* buildCheckRespond(int result, ServerUploadTask* task) const;
    void persist(ServerUploadTask* task);
    bool finalize(ServerUploadTask* task, int* result, QString* error);
    void broadcastProgress(ServerUploadTask* task, int percent, bool finished);
    void dropTask(ServerUploadTask* task, bool removePartFile);
    QString storePathOf(const QString& hash) const;

    QHash<qint64, ServerUploadTask*> m_tasks;
};

#endif // UPLOADTASK_H
