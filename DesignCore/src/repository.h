#ifndef DESIGNCORE_REPOSITORY_H
#define DESIGNCORE_REPOSITORY_H

#include <QByteArray>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>

class QSqlError;

namespace designcore {

/*
 * 云盘元数据仓储（对应设计文档 11 / 12 / 附录 A）：
 * 五张表：users / sessions / blobs / file_entries / upload_sessions
 * 关键点：
 *   - 事务 + SELECT ... FOR UPDATE 行锁保护配额、同名冲突与状态迁移；
 *   - upload_sessions.version 做乐观锁（expectedVersion），防止旧客户端状态覆盖新状态；
 *   - 唯一键兜底：username、(sha256,size_bytes)、blobs.id、file_entries(owner,parent,name_key)；
 *   - finalize 幂等：重复 finalize 直接返回第一次的结果，不重复建 blob / file_entry。
 */
struct RepoResult
{
    enum Status {
        Ok = 0,
        NotFound,
        Conflict,
        QuotaExceeded,
        StaleVersion,
        Overloaded,
        DatabaseError
    };

    Status status = Ok;
    QString detail;

    bool ok() const { return status == Ok; }

    static RepoResult make(Status s, const QString &d = QString())
    {
        RepoResult r;
        r.status = s;
        r.detail = d;
        return r;
    }

    static const char *statusName(Status s)
    {
        switch (s) {
        case Ok: return "Ok";
        case NotFound: return "NotFound";
        case Conflict: return "Conflict";
        case QuotaExceeded: return "QuotaExceeded";
        case StaleVersion: return "StaleVersion";
        case Overloaded: return "Overloaded";
        case DatabaseError: return "DatabaseError";
        }
        return "Unknown";
    }
};

struct BlobRecord
{
    QByteArray id;
    QByteArray sha256;
    qint64 sizeBytes = 0;
    QString storageKey;
};

struct FileEntryRecord
{
    QByteArray id;
    int ownerId = -1;
    QByteArray parentId;
    QString name;
    QByteArray nameKey;
    QByteArray blobId;
    qint64 sizeBytes = 0;
};

struct UploadSessionRow
{
    QByteArray transferId;
    int ownerId = -1;
    QByteArray parentId;
    QString targetName;
    QByteArray nameKey;
    QByteArray sha256;
    qint64 totalSize = 0;
    int chunkSize = 0;
    int state = 0;
    qint64 acceptedOffset = 0;
    qint64 durableOffset = 0;
    int version = 0;
    int conflictPolicy = 0;
    QByteArray resultBlobId;
    QByteArray resultFileId;
    QString resultName;
};

const int kUploadStateActive = 1;
const int kUploadStateCompleted = 2;
const int kUploadStateCancelled = 3;

const int kConflictReject = 0;
const int kConflictReplace = 1;
const int kConflictKeepBoth = 2;

// 同名判定键：去首尾空白 + Unicode 忽略大小写折叠 + UTF-8 字节（写入 name_key VARBINARY）
QByteArray normalizeNameKey(const QString &name);

class MetadataRepository
{
public:
    MetadataRepository();
    ~MetadataRepository();

    static bool ensureDatabase(const QString &host, int port, const QString &user,
                               const QString &password, const QString &dbName,
                               QString *error = nullptr);

    bool open(const QString &host, int port, const QString &user, const QString &password,
              const QString &dbName, QString *error = nullptr);
    void close();
    bool isOpen() const;

    bool ensureSchema(QString *error = nullptr);
    bool resetSchema(QString *error = nullptr);

    // 用户
    RepoResult createUser(const QString &username, const QByteArray &salt, int iterations,
                          const QByteArray &passwordKey, qint64 quotaBytes, qint64 nowMs,
                          int *idOut = nullptr);
    RepoResult findUserByName(const QString &username, int *idOut, QByteArray *saltOut,
                              int *iterationsOut, QByteArray *keyOut, qint64 *quotaOut,
                              qint64 *usedOut);

    // 会话
    RepoResult createSession(int userId, const QByteArray &tokenHash, qint64 expiresAtMs, qint64 nowMs);
    RepoResult findSession(const QByteArray &tokenHash, int *userIdOut, qint64 *expiresAtOut,
                           bool *revokedOut);

    // 上传会话
    RepoResult beginUpload(const QByteArray &transferId, int ownerId, const QByteArray &parentId,
                           const QString &targetName, const QByteArray &nameKey,
                           const QByteArray &sha256, qint64 totalSize, int chunkSize,
                           int conflictPolicy, qint64 expiresAtMs, const QString &temporaryKey,
                           qint64 nowMs, UploadSessionRow *rowOut = nullptr);

    RepoResult checkpoint(const QByteArray &transferId, int ownerId, int expectedVersion,
                          qint64 acceptedOffset, qint64 durableOffset, qint64 nowMs,
                          int *newVersionOut = nullptr);

    RepoResult finalizeUpload(const QByteArray &transferId, int ownerId, int expectedVersion,
                              const QByteArray &sha256, qint64 totalSize,
                              const QString &storageKey, qint64 nowMs,
                              QByteArray *blobIdOut = nullptr, QByteArray *fileIdOut = nullptr,
                              QString *resultNameOut = nullptr);

    // 查询
    RepoResult findBlobByHash(const QByteArray &sha256, qint64 sizeBytes, BlobRecord *out);
    RepoResult findFileEntry(int ownerId, const QByteArray &parentId, const QByteArray &nameKey,
                             FileEntryRecord *out);
    RepoResult listReferencedStorageKeys(QStringList *keysOut);
    RepoResult countBlobsByHash(const QByteArray &sha256, qint64 sizeBytes, int *countOut);
    RepoResult userUsedBytes(int userId, qint64 *usedOut);

private:
    QSqlDatabase db() const;
    static bool execSchemaScript(QSqlDatabase &d, const QString &sql, QString *error);
    static bool isDuplicateKeyError(const QSqlError &e);
    QString makeUniqueName(QSqlDatabase &d, int ownerId, const QByteArray &parentId,
                           const QString &targetName);

    QString m_connName;
};

} // namespace designcore

#endif // DESIGNCORE_REPOSITORY_H