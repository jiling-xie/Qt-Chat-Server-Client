#ifndef UPLOADTASK_H
#define UPLOADTASK_H

#include "protocol.h"

#include <QObject>
#include <QBitArray>
#include <QThreadPool>
#include <QQueue>
#include <QHash>
#include <QList>
#include <QString>

class PDU;

/*
 * 计算文件 SHA-256 的 worker：1MB 增量喂数据，不把整个文件读进内存。
 * 继承 QObject 才能发信号；QObject 必须是第一基类。
 */
class HashTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    explicit HashTask(const QString& path);
    void run() override;

signals:
    void hashReady(const QString& hex);
    void hashFailed(const QString& msg);

private:
    QString m_path;
};

/* 读一个分片并组包，实际发送交给主线程的 Client::sendMsg */
class ShardTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    ShardTask(const QString& path, qint64 offset, int len, qint64 uploadId, int seq);
    void run() override;

signals:
    void chunkReady(PDU* pdu);
    void shardFailed(int seq);

private:
    QString m_path;
    qint64  m_offset;
    int     m_len;
    qint64  m_uploadId;
    int     m_seq;
};

/*
 * 一次上传任务：算 hash -> CHECK_FILE -> 秒传 / 挂共享 / 分片并发上传 -> 等完成包
 * 对象始终活在主线程；分片读盘在 UploadTask 自己的线程池里做。
 */
class UploadTask : public QObject
{
    Q_OBJECT
public:
    UploadTask(const QString& localPath, const QString& remoteDir, QObject* parent = nullptr);
    ~UploadTask();

    void start();
    void cancel();
    void handlePdu(PDU* pdu);

    bool isActive() const { return m_active; }
    qint64 uploadId() const { return m_uploadId; }

signals:
    void progressChanged(int percent, qint64 done, qint64 total);
    void finished(const QString& msg);
    void failed(const QString& msg);
    void sendPdu(PDU* pdu);          // 连接到 Client::sendMsg（跨线程用 QueuedConnection）

private slots:
    void onHashReady(const QString& hex);
    void onHashFailed(const QString& msg);
    void onChunkReady(PDU* pdu);
    void onShardFailed(int seq);
    void scheduleShards();

private:
    void sendCheckRequest();
    void applyCheckResult(int result, qint64 uploadId, int chunkSize, int totalChunks, const QByteArray& bitmap);
    void applyTakeover(qint64 uploadId, int chunkSize, int totalChunks, qint64 fileSize, const QByteArray& bitmap);
    void onChunkRespond(int seq, int result);
    void onDone(int result);
    void abort(const QString& msg);
    qint64 chunkLength(int seq) const;
    void refreshProgress();
    void clearTasks();

private:
    QString m_localPath;
    QString m_remoteDir;
    QString m_fileName;
    qint64  m_fileSize = 0;
    QString m_hashHex;

    qint64 m_uploadId = 0;
    int    m_chunkSize = UPLOAD_CHUNK_SIZE;
    int    m_totalChunks = 0;
    QBitArray m_bitmap;

    int m_inflight = 0;
    int m_nextSeq = 0;
    QQueue<int> m_retryQueue;
    QHash<int,int> m_retryCount;
    qint64 m_doneBytes = 0;

    QThreadPool m_pool;
    QList<QRunnable*> m_tasks;   // 统一在析构里释放，避免 worker 线程里 delete 自己
    bool m_active = true;
    bool m_sharing = false;
};

#endif // UPLOADTASK_H
