#ifndef DESIGNCORE_STORAGE_H
#define DESIGNCORE_STORAGE_H

#include "progress.h"

#include <QByteArray>
#include <QSet>
#include <QString>
#include <QStringList>
#include <functional>
#include <thread>
#include <vector>

namespace designcore {

/*
 * 本地内容寻址存储（对应设计文档 3.3 / 12 / 16.5 / 16.11）：
 *
 *   <root>/staging/<transferKey>.part  上传中的临时文件
 *   <root>/blobs/<aa>/<bb>/<sha256>    完整校验后发布的最终 blob
 *
 * 发布天然幂等：目标路径由内容哈希决定，已存在就丢弃 staging。
 * 发布前必须重新计算完整大小 + SHA-256，校验不过不得进入 blobs。
 */
class BlobStore
{
public:
    explicit BlobStore(const QString &rootDir);

    QString rootDir() const { return m_root; }
    QString stagingPath(const QString &transferKey) const;
    QString storeKeyFor(const QByteArray &sha256) const;
    QString blobPathFor(const QString &storeKey) const;

    bool writeStaging(const QString &transferKey, qint64 offset, const QByteArray &bytes,
                      QString *error = nullptr);
    bool syncStaging(const QString &transferKey, QString *error = nullptr);
    bool truncateStaging(const QString &transferKey, qint64 durableOffset, QString *error = nullptr);
    qint64 stagingSize(const QString &transferKey) const;

    // 完整校验（重新计算 SHA-256 + 大小）-> 归档发布。
    bool finalize(const QString &transferKey, const QByteArray &expectedSha256, qint64 expectedSize,
                  QString *storeKeyOut = nullptr, QString *error = nullptr);

    QStringList listBlobStoreKeys() const;
    QStringList findOrphans(const QSet<QString> &referencedStoreKeys) const;
    bool removeBlob(const QString &storeKey, QString *error = nullptr);

    static QByteArray sha256OfFile(const QString &path, qint64 *sizeOut = nullptr,
                                   QString *error = nullptr);

private:
    QString m_root;
};

/*
 * 存储工作线程池（对应设计文档 13.2 / 21.7）：
 *   - 每个 worker 有独立的有界任务队列（mutex + condition_variable）；
 *   - 按 transferId 做稳定哈希，同一上传的 open/write/checkpoint/finalize 固定进入同一个
 *     worker 队列，按 FIFO 串行执行，因此不需要给每个 staging 文件单独加锁；
 *   - 队列满时 submit 返回 false（Overloaded），让调用方感知背压。
 */
class StorageExecutor
{
public:
    typedef std::function<void()> Job;

    explicit StorageExecutor(int workerCount = 2, size_t queueCapacity = 8);
    ~StorageExecutor();

    bool submit(const QByteArray &key, const Job &job);
    int workerIndexForKey(const QByteArray &key) const;
    size_t pendingCount() const;
    void shutdown();

private:
    std::vector<BoundedQueue<Job> *> m_queues;
    std::vector<std::thread> m_threads;
};

} // namespace designcore

#endif // DESIGNCORE_STORAGE_H