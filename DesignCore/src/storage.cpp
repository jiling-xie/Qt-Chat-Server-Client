#include "storage.h"
#include "security.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>

#ifdef Q_OS_WIN
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace designcore {

namespace {

void setError(QString *error, const QString &msg)
{
    if (error) *error = msg;
}

// 把文件内容真正刷到稳定存储（fsync / FlushFileBuffers）。
// 注意：QFile::flush() 只是把用户态缓冲交给操作系统 page cache，
// 断电时仍可能丢；durableOffset 只能建立在 fsync 成功之后。
bool syncFileToDisk(QFile &f)
{
    if (!f.flush()) return false;
#ifdef Q_OS_WIN
    const qintptr raw = f.handle();
    HANDLE h = reinterpret_cast<HANDLE>(raw);
    if (h != INVALID_HANDLE_VALUE && h != nullptr && FlushFileBuffers(h)) {
        return true;
    }
    // 某些 Qt 构建里 handle() 返回的是 CRT 文件描述符，退化用 _commit
    return _commit(static_cast<int>(raw)) == 0;
#else
    return ::fsync(static_cast<int>(f.handle())) == 0;
#endif
}

} // namespace

/* -------------------------------- BlobStore -------------------------------- */

BlobStore::BlobStore(const QString &rootDir)
    : m_root(QDir(rootDir).absolutePath())
{
}

QString BlobStore::stagingPath(const QString &transferKey) const
{
    return m_root + QStringLiteral("/staging/") + transferKey + QStringLiteral(".part");
}

QString BlobStore::storeKeyFor(const QByteArray &sha256Digest) const
{
    const QString hex = QString::fromLatin1(sha256Digest.toHex());
    // 两级十六进制前缀分桶，避免单目录文件过多
    return QStringLiteral("blobs/%1/%2/%3").arg(hex.left(2), hex.mid(2, 2), hex);
}

QString BlobStore::blobPathFor(const QString &storeKey) const
{
    return m_root + QStringLiteral("/") + storeKey;
}

bool BlobStore::writeStaging(const QString &transferKey, qint64 offset, const QByteArray &bytes,
                             QString *error)
{
    if (offset < 0) {
        setError(error, QStringLiteral("offset 非法"));
        return false;
    }
    const QString path = stagingPath(transferKey);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        setError(error, QStringLiteral("创建 staging 目录失败"));
        return false;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadWrite)) {
        setError(error, QStringLiteral("打开 staging 文件失败: ") + f.errorString());
        return false;
    }
    if (!f.seek(offset)) {
        setError(error, QStringLiteral("staging 定位失败"));
        return false;
    }
    const qint64 written = f.write(bytes);
    if (written != bytes.size()) {
        setError(error, QStringLiteral("staging 写入不完整"));
        return false;
    }
    f.flush();
    f.close();
    return true;
}

bool BlobStore::syncStaging(const QString &transferKey, QString *error)
{
    QFile f(stagingPath(transferKey));
    if (!f.open(QIODevice::ReadWrite)) {
        setError(error, QStringLiteral("打开 staging 文件失败(同步)"));
        return false;
    }
    if (!syncFileToDisk(f)) {
        setError(error, QStringLiteral("staging fsync 失败"));
        return false;
    }
    f.close();
    return true;
}

bool BlobStore::truncateStaging(const QString &transferKey, qint64 durableOffset, QString *error)
{
    if (durableOffset < 0) {
        setError(error, QStringLiteral("durableOffset 非法"));
        return false;
    }
    QFile f(stagingPath(transferKey));
    if (!f.open(QIODevice::ReadWrite)) {
        setError(error, QStringLiteral("打开 staging 文件失败(截断)"));
        return false;
    }
    // 恢复时把文件截回 durableOffset，丢掉断电遗留的半截数据
    if (!f.resize(durableOffset) || !syncFileToDisk(f)) {
        setError(error, QStringLiteral("staging 截断失败"));
        return false;
    }
    f.close();
    return true;
}

qint64 BlobStore::stagingSize(const QString &transferKey) const
{
    return QFileInfo(stagingPath(transferKey)).size();
}

QByteArray BlobStore::sha256OfFile(const QString &path, qint64 *sizeOut, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("无法读取文件: ") + path);
        return QByteArray();
    }
    QCryptographicHash h(QCryptographicHash::Sha256);
    qint64 total = 0;
    while (!f.atEnd()) {
        const QByteArray chunk = f.read(1024 * 1024); // 1MB 流式缓冲，不整文件读进内存
        if (chunk.isEmpty() && f.error() != QFileDevice::NoError) {
            setError(error, QStringLiteral("读取文件出错: ") + path);
            return QByteArray();
        }
        h.addData(chunk);
        total += chunk.size();
    }
    if (sizeOut) *sizeOut = total;
    return h.result();
}

bool BlobStore::finalize(const QString &transferKey, const QByteArray &expectedSha256,
                         qint64 expectedSize, QString *storeKeyOut, QString *error)
{
    const QString staging = stagingPath(transferKey);

    {
        QFile f(staging);
        if (!f.open(QIODevice::ReadWrite)) {
            setError(error, QStringLiteral("staging 文件不存在或无法打开"));
            return false;
        }
        if (!syncFileToDisk(f)) {
            setError(error, QStringLiteral("发布前 fsync 失败"));
            return false;
        }
        f.close();
    }

    // 完整校验：不信任任何之前收到的 offset / 位图，重新从 staging 实际内容计算
    qint64 actualSize = -1;
    const QByteArray actual = sha256OfFile(staging, &actualSize, error);
    if (actual.isEmpty()) return false;
    if (actualSize != expectedSize) {
        setError(error, QStringLiteral("完整文件大小不符，保留 staging 待排查"));
        return false;
    }
    if (!constantTimeEquals(actual, expectedSha256)) {
        setError(error, QStringLiteral("完整 SHA-256 校验失败，保留 staging 待排查"));
        return false;
    }

    const QString storeKey = storeKeyFor(actual);
    const QString target = blobPathFor(storeKey);
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
        setError(error, QStringLiteral("创建 blob 目录失败"));
        return false;
    }

    if (QFile::exists(target)) {
        // 内容寻址：同内容 blob 已存在，直接丢掉本次 staging（幂等发布）
        QFile::remove(staging);
    } else if (!QFile::rename(staging, target)) {
        if (QFile::exists(target)) {
            QFile::remove(staging); // 并发发布同内容：对方已发布成功，同样视为成功
        } else {
            setError(error, QStringLiteral("staging 重命名到 blob 失败"));
            return false;
        }
    }

    if (storeKeyOut) *storeKeyOut = storeKey;
    return true;
}

QStringList BlobStore::listBlobStoreKeys() const
{
    QStringList keys;
    const QDir root(m_root);
    const QString blobsDir = root.absoluteFilePath(QStringLiteral("blobs"));
    if (!QDir(blobsDir).exists()) return keys;

    QDirIterator it(blobsDir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString filePath = it.next();
        QString rel = root.relativeFilePath(filePath);
        rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
        keys.append(rel);
    }
    return keys;
}

QStringList BlobStore::findOrphans(const QSet<QString> &referencedStoreKeys) const
{
    // 孤儿对账：磁盘上有、但数据库 blobs 表没引用的 blob
    QStringList orphans;
    const QStringList all = listBlobStoreKeys();
    for (int i = 0; i < all.size(); ++i) {
        if (!referencedStoreKeys.contains(all.at(i))) {
            orphans.append(all.at(i));
        }
    }
    return orphans;
}

bool BlobStore::removeBlob(const QString &storeKey, QString *error)
{
    const QString path = blobPathFor(storeKey);
    if (!QFile::exists(path)) {
        setError(error, QStringLiteral("blob 不存在"));
        return false;
    }
    if (!QFile::remove(path)) {
        setError(error, QStringLiteral("删除 blob 失败"));
        return false;
    }
    return true;
}

/* ------------------------------ StorageExecutor ----------------------------- */

StorageExecutor::StorageExecutor(int workerCount, size_t queueCapacity)
{
    if (workerCount < 1) workerCount = 1;
    for (int i = 0; i < workerCount; ++i) {
        BoundedQueue<Job> *q = new BoundedQueue<Job>(queueCapacity);
        m_queues.push_back(q);
        m_threads.push_back(std::thread([q]() {
            Job job;
            while (q->pop(job)) {
                if (job) job();
            }
        }));
    }
}

StorageExecutor::~StorageExecutor()
{
    shutdown();
}

bool StorageExecutor::submit(const QByteArray &key, const Job &job)
{
    if (m_queues.empty()) return false;
    return m_queues.at(size_t(workerIndexForKey(key)))->push(job);
}

int StorageExecutor::workerIndexForKey(const QByteArray &key) const
{
    if (m_queues.empty()) return -1;
    const uint h = qHash(key);
    return int(h % uint(m_queues.size()));
}

size_t StorageExecutor::pendingCount() const
{
    size_t n = 0;
    for (size_t i = 0; i < m_queues.size(); ++i) {
        n += m_queues[i]->size();
    }
    return n;
}

void StorageExecutor::shutdown()
{
    for (size_t i = 0; i < m_queues.size(); ++i) {
        m_queues[i]->close(); // 关闭后 worker 把剩余任务做完再退出
    }
    for (size_t i = 0; i < m_threads.size(); ++i) {
        if (m_threads[i].joinable()) m_threads[i].join();
    }
    for (size_t i = 0; i < m_queues.size(); ++i) {
        delete m_queues[i];
    }
    m_queues.clear();
    m_threads.clear();
}

} // namespace designcore