#include "repository.h"
#include "security.h"

#include <QFile>
#include <QSqlDriver>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace designcore {

namespace {

int g_repoConnCounter = 0;

void setErr(QString *error, const QString &msg)
{
    if (error) *error = msg;
}

// 事务控制：正常走 QSqlDatabase::transaction()/commit()；
// 若当前 QMYSQL 驱动未声明 Transactions 特性，则直接发 SQL 开启/提交事务
//（InnoDB 的 START TRANSACTION / COMMIT / ROLLBACK 与驱动封装等价）。
bool driverHasTransactions(QSqlDatabase &d)
{
    return d.driver() != nullptr && d.driver()->hasFeature(QSqlDriver::Transactions);
}

bool beginTransaction(QSqlDatabase &d, QString *error)
{
    if (driverHasTransactions(d)) {
        if (d.transaction()) return true;
        setErr(error, d.lastError().text());
        return false;
    }
    QSqlQuery q(d);
    if (!q.exec(QStringLiteral("START TRANSACTION"))) {
        setErr(error, q.lastError().text());
        return false;
    }
    return true;
}

bool commitTransaction(QSqlDatabase &d, QString *error)
{
    if (driverHasTransactions(d)) {
        if (d.commit()) return true;
        setErr(error, d.lastError().text());
        return false;
    }
    QSqlQuery q(d);
    if (!q.exec(QStringLiteral("COMMIT"))) {
        setErr(error, q.lastError().text());
        return false;
    }
    return true;
}

void rollbackTransaction(QSqlDatabase &d)
{
    if (driverHasTransactions(d)) {
        d.rollback();
        return;
    }
    QSqlQuery q(d);
    q.exec(QStringLiteral("ROLLBACK"));
}

QByteArray colBytes(const QSqlQuery &q, int i) { return q.value(i).toByteArray(); }
QString colStr(const QSqlQuery &q, int i) { return q.value(i).toString(); }
qint64 colI64(const QSqlQuery &q, int i) { return q.value(i).toLongLong(); }
int colInt(const QSqlQuery &q, int i) { return q.value(i).toInt(); }

} // namespace

QByteArray normalizeNameKey(const QString &name)
{
    return name.trimmed().toCaseFolded().toUtf8();
}

MetadataRepository::MetadataRepository() = default;

MetadataRepository::~MetadataRepository()
{
    close();
}

QSqlDatabase MetadataRepository::db() const
{
    return QSqlDatabase::database(m_connName);
}

bool MetadataRepository::isOpen() const
{
    if (m_connName.isEmpty()) return false;
    QSqlDatabase d = QSqlDatabase::database(m_connName, false);
    return d.isOpen();
}

bool MetadataRepository::isDuplicateKeyError(const QSqlError &e)
{
    return e.nativeErrorCode() == QStringLiteral("1062")
        || e.text().contains(QStringLiteral("Duplicate"), Qt::CaseInsensitive);
}

bool MetadataRepository::ensureDatabase(const QString &host, int port, const QString &user,
                                        const QString &password, const QString &dbName,
                                        QString *error)
{
    const QString connName = QStringLiteral("designcore_bootstrap_%1").arg(++g_repoConnCounter);
    bool ok = false;
    {
        QSqlDatabase d = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), connName);
        d.setHostName(host);
        d.setPort(port);
        d.setUserName(user);
        d.setPassword(password);
        d.setDatabaseName(QStringLiteral("mysql"));
        if (!d.open()) {
            setErr(error, QStringLiteral("连接 MySQL 失败: ") + d.lastError().text());
        } else {
            QSqlQuery q(d);
            const QString sql = QStringLiteral("CREATE DATABASE IF NOT EXISTS `%1` CHARACTER SET utf8mb4 COLLATE utf8mb4_general_ci").arg(dbName);
            if (!q.exec(sql)) {
                setErr(error, QStringLiteral("创建数据库失败: ") + q.lastError().text());
            } else {
                ok = true;
            }
            d.close();
        }
    }
    QSqlDatabase::removeDatabase(connName);
    return ok;
}

bool MetadataRepository::open(const QString &host, int port, const QString &user,
                              const QString &password, const QString &dbName, QString *error)
{
    close();
    const QString connName = QStringLiteral("designcore_repo_%1").arg(++g_repoConnCounter);
    bool ok = false;
    {
        QSqlDatabase d = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), connName);
        d.setHostName(host);
        d.setPort(port);
        d.setUserName(user);
        d.setPassword(password);
        d.setDatabaseName(dbName);
        if (!d.open()) {
            setErr(error, QStringLiteral("打开数据库失败: ") + d.lastError().text());
        } else {
            ok = true;
        }
    }
    if (ok) {
        m_connName = connName;
    } else {
        QSqlDatabase::removeDatabase(connName);
    }
    return ok;
}

void MetadataRepository::close()
{
    if (m_connName.isEmpty()) return;
    {
        QSqlDatabase d = QSqlDatabase::database(m_connName, false);
        if (d.isOpen()) d.close();
    }
    QSqlDatabase::removeDatabase(m_connName);
    m_connName.clear();
}

bool MetadataRepository::execSchemaScript(QSqlDatabase &d, const QString &sql, QString *error)
{
    const QStringList parts = sql.split(QLatin1Char(';'));
    for (int i = 0; i < parts.size(); ++i) {
        const QStringList lines = parts.at(i).split(QLatin1Char('\n'));
        QString stmt;
        for (int j = 0; j < lines.size(); ++j) {
            const QString trimmed = lines.at(j).trimmed();
            if (trimmed.startsWith(QStringLiteral("--"))) continue; // 跳过注释行
            if (!trimmed.isEmpty()) stmt += lines.at(j) + QLatin1Char('\n');
        }
        stmt = stmt.trimmed();
        if (stmt.isEmpty()) continue;
        QSqlQuery q(d);
        if (!q.exec(stmt)) {
            setErr(error, QStringLiteral("执行 schema 失败: ") + q.lastError().text());
            return false;
        }
    }
    return true;
}

bool MetadataRepository::ensureSchema(QString *error)
{
    QFile f(QStringLiteral(":/designcore/schema.sql"));
    if (!f.open(QIODevice::ReadOnly)) {
        setErr(error, QStringLiteral("无法读取内嵌 schema.sql"));
        return false;
    }
    const QString sql = QString::fromUtf8(f.readAll());
    QSqlDatabase d = db();
    return execSchemaScript(d, sql, error);
}

bool MetadataRepository::resetSchema(QString *error)
{
    QSqlDatabase d = db();
    // 先删带外键的子表，再删父表
    const char *drops[] = {
        "DROP TABLE IF EXISTS upload_sessions",
        "DROP TABLE IF EXISTS file_entries",
        "DROP TABLE IF EXISTS sessions",
        "DROP TABLE IF EXISTS blobs",
        "DROP TABLE IF EXISTS users"
    };
    for (int i = 0; i < 5; ++i) {
        QSqlQuery q(d);
        if (!q.exec(QString::fromLatin1(drops[i]))) {
            setErr(error, q.lastError().text());
            return false;
        }
    }
    return ensureSchema(error);
}

/* ----------------------------------- 用户 ---------------------------------- */

RepoResult MetadataRepository::createUser(const QString &username, const QByteArray &salt, int iterations,
                                          const QByteArray &passwordKey, qint64 quotaBytes, qint64 nowMs,
                                          int *idOut)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("INSERT INTO users (username, password_salt, password_iterations, password_key, "
                             "quota_bytes, used_bytes, created_at) VALUES (?, ?, ?, ?, ?, 0, ?)"));
    q.addBindValue(username);
    q.addBindValue(salt);
    q.addBindValue(iterations);
    q.addBindValue(passwordKey);
    q.addBindValue(qlonglong(quotaBytes));
    q.addBindValue(qlonglong(nowMs));
    if (!q.exec()) {
        if (isDuplicateKeyError(q.lastError())) {
            return RepoResult::make(RepoResult::Conflict, QStringLiteral("用户名已存在"));
        }
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (idOut) *idOut = q.lastInsertId().toInt();
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::findUserByName(const QString &username, int *idOut, QByteArray *saltOut,
                                              int *iterationsOut, QByteArray *keyOut, qint64 *quotaOut,
                                              qint64 *usedOut)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT id, password_salt, password_iterations, password_key, quota_bytes, used_bytes "
                             "FROM users WHERE username = ?"));
    q.addBindValue(username);
    if (!q.exec()) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (!q.next()) {
        return RepoResult::make(RepoResult::NotFound, QStringLiteral("用户不存在"));
    }
    if (idOut) *idOut = colInt(q, 0);
    if (saltOut) *saltOut = colBytes(q, 1);
    if (iterationsOut) *iterationsOut = colInt(q, 2);
    if (keyOut) *keyOut = colBytes(q, 3);
    if (quotaOut) *quotaOut = colI64(q, 4);
    if (usedOut) *usedOut = colI64(q, 5);
    return RepoResult::make(RepoResult::Ok);
}

/* ----------------------------------- 会话 ---------------------------------- */

RepoResult MetadataRepository::createSession(int userId, const QByteArray &tokenHash, qint64 expiresAtMs, qint64 nowMs)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("INSERT INTO sessions (token_hash, user_id, expires_at, revoked, created_at) "
                             "VALUES (?, ?, ?, 0, ?)"));
    q.addBindValue(tokenHash);
    q.addBindValue(userId);
    q.addBindValue(qlonglong(expiresAtMs));
    q.addBindValue(qlonglong(nowMs));
    if (!q.exec()) {
        if (isDuplicateKeyError(q.lastError())) {
            return RepoResult::make(RepoResult::Conflict, QStringLiteral("会话已存在"));
        }
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::findSession(const QByteArray &tokenHash, int *userIdOut, qint64 *expiresAtOut,
                                           bool *revokedOut)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT user_id, expires_at, revoked FROM sessions WHERE token_hash = ?"));
    q.addBindValue(tokenHash);
    if (!q.exec()) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (!q.next()) {
        return RepoResult::make(RepoResult::NotFound, QStringLiteral("会话不存在"));
    }
    if (userIdOut) *userIdOut = colInt(q, 0);
    if (expiresAtOut) *expiresAtOut = colI64(q, 1);
    if (revokedOut) *revokedOut = colInt(q, 2) != 0;
    return RepoResult::make(RepoResult::Ok);
}

/* --------------------------------- 上传会话 -------------------------------- */

RepoResult MetadataRepository::beginUpload(const QByteArray &transferId, int ownerId, const QByteArray &parentId,
                                           const QString &targetName, const QByteArray &nameKey,
                                           const QByteArray &sha256, qint64 totalSize, int chunkSize,
                                           int conflictPolicy, qint64 expiresAtMs, const QString &temporaryKey,
                                           qint64 nowMs, UploadSessionRow *rowOut)
{
    QSqlDatabase d = db();
    QString txErr;
    if (!beginTransaction(d, &txErr)) {
        return RepoResult::make(RepoResult::DatabaseError, QStringLiteral("beginUpload start tx: ") + txErr);
    }

    // 1) 行锁查 transfer_id：重复的初始化请求（网络重试）返回已有会话，保证幂等
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral(
            "SELECT owner_id, parent_id, target_name, name_key, sha256, total_size, chunk_size, state, "
            "accepted_offset, durable_offset, version, conflict_policy, result_blob_id, result_file_id, result_name "
            "FROM upload_sessions WHERE transfer_id = ? FOR UPDATE"));
        q.addBindValue(transferId);
        if (!q.exec()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, QStringLiteral("beginUpload select exist: ") + err);
        }
        if (q.next()) {
            UploadSessionRow row;
            row.transferId = transferId;
            row.ownerId = colInt(q, 0);
            row.parentId = colBytes(q, 1);
            row.targetName = colStr(q, 2);
            row.nameKey = colBytes(q, 3);
            row.sha256 = colBytes(q, 4);
            row.totalSize = colI64(q, 5);
            row.chunkSize = colInt(q, 6);
            row.state = colInt(q, 7);
            row.acceptedOffset = colI64(q, 8);
            row.durableOffset = colI64(q, 9);
            row.version = colInt(q, 10);
            row.conflictPolicy = colInt(q, 11);
            row.resultBlobId = colBytes(q, 12);
            row.resultFileId = colBytes(q, 13);
            row.resultName = colStr(q, 14);

            const bool same = row.ownerId == ownerId && row.parentId == parentId && row.nameKey == nameKey
                && row.sha256 == sha256 && row.totalSize == totalSize && row.chunkSize == chunkSize;
            commitTransaction(d, nullptr); // 只读事务，提交以释放行锁
            if (!same) {
                return RepoResult::make(RepoResult::Conflict, QStringLiteral("transferId 已存在但参数不一致"));
            }
            if (rowOut) *rowOut = row;
            return RepoResult::make(RepoResult::Ok);
        }
    }

    // 2) 锁用户行：入口配额预检查
    qint64 quotaBytes = 0;
    qint64 usedBytes = 0;
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral("SELECT quota_bytes, used_bytes FROM users WHERE id = ? FOR UPDATE"));
        q.addBindValue(ownerId);
        if (!q.exec()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, QStringLiteral("beginUpload lock user: ") + err);
        }
        if (!q.next()) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::NotFound, QStringLiteral("用户不存在"));
        }
        quotaBytes = colI64(q, 0);
        usedBytes = colI64(q, 1);
    }
    if (usedBytes + totalSize > quotaBytes) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::QuotaExceeded, QStringLiteral("配额不足"));
    }

    // 3) 创建上传会话
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral(
            "INSERT INTO upload_sessions (transfer_id, owner_id, parent_id, target_name, name_key, sha256, "
            "total_size, chunk_size, state, accepted_offset, durable_offset, version, conflict_policy, "
            "temporary_key, expires_at, result_blob_id, result_file_id, result_name, created_at, updated_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, 1, 0, 0, 0, ?, ?, ?, NULL, NULL, NULL, ?, ?)"));
        q.addBindValue(transferId);
        q.addBindValue(ownerId);
        q.addBindValue(parentId);
        q.addBindValue(targetName);
        q.addBindValue(nameKey);
        q.addBindValue(sha256);
        q.addBindValue(qlonglong(totalSize));
        q.addBindValue(chunkSize);
        q.addBindValue(conflictPolicy);
        q.addBindValue(temporaryKey);
        q.addBindValue(qlonglong(expiresAtMs));
        q.addBindValue(qlonglong(nowMs));
        q.addBindValue(qlonglong(nowMs));
        if (!q.exec()) {
            const QSqlError e = q.lastError();
            rollbackTransaction(d);
            if (isDuplicateKeyError(e)) {
                return RepoResult::make(RepoResult::Conflict, QStringLiteral("transferId 冲突"));
            }
            return RepoResult::make(RepoResult::DatabaseError, e.text());
        }
    }

    QString commitErr;
    if (!commitTransaction(d, &commitErr)) {
        return RepoResult::make(RepoResult::DatabaseError, QStringLiteral("beginUpload commit: ") + commitErr);
    }

    if (rowOut) {
        UploadSessionRow row;
        row.transferId = transferId;
        row.ownerId = ownerId;
        row.parentId = parentId;
        row.targetName = targetName;
        row.nameKey = nameKey;
        row.sha256 = sha256;
        row.totalSize = totalSize;
        row.chunkSize = chunkSize;
        row.state = kUploadStateActive;
        row.acceptedOffset = 0;
        row.durableOffset = 0;
        row.version = 0;
        row.conflictPolicy = conflictPolicy;
        *rowOut = row;
    }
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::checkpoint(const QByteArray &transferId, int ownerId, int expectedVersion,
                                          qint64 acceptedOffset, qint64 durableOffset, qint64 nowMs,
                                          int *newVersionOut)
{
    QSqlDatabase d = db();
    QString txErr;
    if (!beginTransaction(d, &txErr)) {
        return RepoResult::make(RepoResult::DatabaseError, txErr);
    }

    int state = 0;
    int version = 0;
    qint64 curAccepted = 0;
    qint64 curDurable = 0;
    qint64 totalSize = 0;
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral(
            "SELECT state, version, accepted_offset, durable_offset, total_size "
            "FROM upload_sessions WHERE transfer_id = ? AND owner_id = ? FOR UPDATE"));
        q.addBindValue(transferId);
        q.addBindValue(ownerId);
        if (!q.exec()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
        if (!q.next()) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::NotFound, QStringLiteral("上传会话不存在"));
        }
        state = colInt(q, 0);
        version = colInt(q, 1);
        curAccepted = colI64(q, 2);
        curDurable = colI64(q, 3);
        totalSize = colI64(q, 4);
    }

    if (state != kUploadStateActive) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::Conflict, QStringLiteral("上传会话不在进行中"));
    }
    if (version != expectedVersion) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::StaleVersion, QStringLiteral("版本已变化，拒绝旧 checkpoint"));
    }
    // 单调性 + 范围校验：accepted/durable 都不能回退，durable 不能越过 accepted 或总大小
    if (acceptedOffset < curAccepted || acceptedOffset > totalSize
        || durableOffset < curDurable || durableOffset > acceptedOffset) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::Conflict, QStringLiteral("checkpoint 进度不合法"));
    }

    {
        QSqlQuery u(d);
        u.prepare(QStringLiteral(
            "UPDATE upload_sessions SET accepted_offset = ?, durable_offset = ?, version = version + 1, updated_at = ? "
            "WHERE transfer_id = ? AND owner_id = ? AND version = ? AND state = ?"));
        u.addBindValue(qlonglong(acceptedOffset));
        u.addBindValue(qlonglong(durableOffset));
        u.addBindValue(qlonglong(nowMs));
        u.addBindValue(transferId);
        u.addBindValue(ownerId);
        u.addBindValue(expectedVersion);
        u.addBindValue(kUploadStateActive);
        if (!u.exec()) {
            const QString err = u.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
        if (u.numRowsAffected() != 1) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::StaleVersion, QStringLiteral("乐观锁更新失败"));
        }
    }

    QString commitErr;
    if (!commitTransaction(d, &commitErr)) {
        return RepoResult::make(RepoResult::DatabaseError, commitErr);
    }
    if (newVersionOut) *newVersionOut = version + 1;
    return RepoResult::make(RepoResult::Ok);
}

QString MetadataRepository::makeUniqueName(QSqlDatabase &d, int ownerId, const QByteArray &parentId,
                                           const QString &targetName)
{
    QString base = targetName;
    QString ext;
    const int dot = targetName.lastIndexOf(QLatin1Char('.'));
    if (dot > 0) {
        base = targetName.left(dot);
        ext = targetName.mid(dot); // 包含 '.'
    }
    for (int n = 1; n <= 10000; ++n) {
        const QString candidate = QStringLiteral("%1(%2)%3").arg(base).arg(n).arg(ext);
        const QByteArray key = normalizeNameKey(candidate);
        if (key.size() > 255) return QString();
        QSqlQuery q(d);
        q.prepare(QStringLiteral(
            "SELECT id FROM file_entries WHERE owner_id = ? AND parent_id = ? AND name_key = ? FOR UPDATE"));
        q.addBindValue(ownerId);
        q.addBindValue(parentId);
        q.addBindValue(key);
        if (!q.exec()) return QString();
        if (!q.next()) return candidate;
    }
    return QString();
}

RepoResult MetadataRepository::finalizeUpload(const QByteArray &transferId, int ownerId, int expectedVersion,
                                              const QByteArray &sha256, qint64 totalSize,
                                              const QString &storageKey, qint64 nowMs,
                                              QByteArray *blobIdOut, QByteArray *fileIdOut,
                                              QString *resultNameOut)
{
    QSqlDatabase d = db();
    QString txErr;
    if (!beginTransaction(d, &txErr)) {
        return RepoResult::make(RepoResult::DatabaseError, txErr);
    }

    int rowOwnerId = -1;
    QByteArray parentId;
    QString targetName;
    QByteArray nameKey;
    QByteArray rowSha256;
    qint64 rowTotalSize = 0;
    int state = 0;
    qint64 acceptedOffset = 0;
    int version = 0;
    int conflictPolicy = kConflictReject;
    QByteArray storedBlobId;
    QByteArray storedFileId;
    QString storedResultName;

    // 1) 锁上传会话行
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral(
            "SELECT owner_id, parent_id, target_name, name_key, sha256, total_size, state, accepted_offset, "
            "version, conflict_policy, result_blob_id, result_file_id, result_name "
            "FROM upload_sessions WHERE transfer_id = ? FOR UPDATE"));
        q.addBindValue(transferId);
        if (!q.exec()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
        if (!q.next()) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::NotFound, QStringLiteral("上传会话不存在"));
        }
        rowOwnerId = colInt(q, 0);
        parentId = colBytes(q, 1);
        targetName = colStr(q, 2);
        nameKey = colBytes(q, 3);
        rowSha256 = colBytes(q, 4);
        rowTotalSize = colI64(q, 5);
        state = colInt(q, 6);
        acceptedOffset = colI64(q, 7);
        version = colInt(q, 8);
        conflictPolicy = colInt(q, 9);
        storedBlobId = colBytes(q, 10);
        storedFileId = colBytes(q, 11);
        storedResultName = colStr(q, 12);
    }

    if (rowOwnerId != ownerId) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::NotFound, QStringLiteral("上传会话不存在"));
    }

    // 幂等：已经 finalize 过的上传，重试时直接返回第一次的结果
    if (state == kUploadStateCompleted) {
        commitTransaction(d, nullptr);
        if (blobIdOut) *blobIdOut = storedBlobId;
        if (fileIdOut) *fileIdOut = storedFileId;
        if (resultNameOut) *resultNameOut = storedResultName;
        return RepoResult::make(RepoResult::Ok);
    }
    if (state != kUploadStateActive) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::Conflict, QStringLiteral("上传会话已取消或不可提交"));
    }
    if (version != expectedVersion) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::StaleVersion, QStringLiteral("版本已变化，拒绝旧 finalize"));
    }
    if (acceptedOffset < rowTotalSize) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::Conflict, QStringLiteral("仍有分片未被接受，不能 finalize"));
    }
    if (rowSha256 != sha256 || rowTotalSize != totalSize) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::Conflict, QStringLiteral("finalize 参数与会话记录不一致"));
    }

    // 2) 锁用户行（配额）
    qint64 quotaBytes = 0;
    qint64 usedBytes = 0;
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral("SELECT quota_bytes, used_bytes FROM users WHERE id = ? FOR UPDATE"));
        q.addBindValue(ownerId);
        if (!q.exec()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, QStringLiteral("beginUpload lock user: ") + err);
        }
        if (!q.next()) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::NotFound, QStringLiteral("用户不存在"));
        }
        quotaBytes = colI64(q, 0);
        usedBytes = colI64(q, 1);
    }

    // 3) blob：按 (sha256, size) 内容寻址，只允许存在一条记录
    {
        QSqlQuery ins(d);
        ins.prepare(QStringLiteral(
            "INSERT INTO blobs (id, sha256, size_bytes, storage_key, status, created_at) VALUES (?, ?, ?, ?, 1, ?) "
            "ON DUPLICATE KEY UPDATE id = id"));
        ins.addBindValue(randomBytes(16));
        ins.addBindValue(sha256);
        ins.addBindValue(qlonglong(totalSize));
        ins.addBindValue(storageKey);
        ins.addBindValue(qlonglong(nowMs));
        if (!ins.exec()) {
            const QString err = ins.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
    }
    QByteArray blobId;
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral("SELECT id, storage_key FROM blobs WHERE sha256 = ? AND size_bytes = ?"));
        q.addBindValue(sha256);
        q.addBindValue(qlonglong(totalSize));
        if (!q.exec() || !q.next()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, QStringLiteral("blob 记录读取失败: ") + err);
        }
        blobId = colBytes(q, 0);
    }

    // 4) 目标目录同名检查（行锁）
    bool hasExisting = false;
    QByteArray existingId;
    qint64 existingSize = 0;
    {
        QSqlQuery q(d);
        q.prepare(QStringLiteral(
            "SELECT id, size_bytes FROM file_entries WHERE owner_id = ? AND parent_id = ? AND name_key = ? FOR UPDATE"));
        q.addBindValue(ownerId);
        q.addBindValue(parentId);
        q.addBindValue(nameKey);
        if (!q.exec()) {
            const QString err = q.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
        if (q.next()) {
            hasExisting = true;
            existingId = colBytes(q, 0);
            existingSize = colI64(q, 1);
        }
    }

    QByteArray fileId = randomBytes(16);
    QString finalName = targetName;
    qint64 newUsed = usedBytes + totalSize;

    if (hasExisting) {
        if (conflictPolicy == kConflictReject) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::Conflict, QStringLiteral("目标目录已存在同名文件"));
        }
        if (conflictPolicy == kConflictReplace) {
            QSqlQuery u(d);
            u.prepare(QStringLiteral(
                "UPDATE file_entries SET blob_id = ?, size_bytes = ?, version = version + 1, updated_at = ? WHERE id = ?"));
            u.addBindValue(blobId);
            u.addBindValue(qlonglong(totalSize));
            u.addBindValue(qlonglong(nowMs));
            u.addBindValue(existingId);
            if (!u.exec()) {
                const QString err = u.lastError().text();
                rollbackTransaction(d);
                return RepoResult::make(RepoResult::DatabaseError, err);
            }
            fileId = existingId;
            newUsed = usedBytes - existingSize + totalSize;
            if (newUsed < 0) newUsed = 0;
        } else {
            // KeepBoth：生成不冲突的 base(n).ext
            finalName = makeUniqueName(d, ownerId, parentId, targetName);
            if (finalName.isEmpty()) {
                rollbackTransaction(d);
                return RepoResult::make(RepoResult::Conflict, QStringLiteral("无法生成不冲突的文件名"));
            }
            QSqlQuery ins(d);
            ins.prepare(QStringLiteral(
                "INSERT INTO file_entries (id, owner_id, parent_id, name, name_key, blob_id, size_bytes, version, created_at, updated_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?, ?)"));
            ins.addBindValue(fileId);
            ins.addBindValue(ownerId);
            ins.addBindValue(parentId);
            ins.addBindValue(finalName);
            ins.addBindValue(normalizeNameKey(finalName));
            ins.addBindValue(blobId);
            ins.addBindValue(qlonglong(totalSize));
            ins.addBindValue(qlonglong(nowMs));
            ins.addBindValue(qlonglong(nowMs));
            if (!ins.exec()) {
                const QSqlError e = ins.lastError();
                rollbackTransaction(d);
                if (isDuplicateKeyError(e)) {
                    return RepoResult::make(RepoResult::Conflict, QStringLiteral("并发写入同名文件冲突"));
                }
                return RepoResult::make(RepoResult::DatabaseError, e.text());
            }
        }
    } else {
        QSqlQuery ins(d);
        ins.prepare(QStringLiteral(
            "INSERT INTO file_entries (id, owner_id, parent_id, name, name_key, blob_id, size_bytes, version, created_at, updated_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?, ?)"));
        ins.addBindValue(fileId);
        ins.addBindValue(ownerId);
        ins.addBindValue(parentId);
        ins.addBindValue(finalName);
        ins.addBindValue(nameKey);
        ins.addBindValue(blobId);
        ins.addBindValue(qlonglong(totalSize));
        ins.addBindValue(qlonglong(nowMs));
        ins.addBindValue(qlonglong(nowMs));
        if (!ins.exec()) {
            const QSqlError e = ins.lastError();
            rollbackTransaction(d);
            if (isDuplicateKeyError(e)) {
                // 唯一键 (owner, parent, name_key) 兜底：并发写入同名文件
                return RepoResult::make(RepoResult::Conflict, QStringLiteral("并发写入同名文件冲突"));
            }
            return RepoResult::make(RepoResult::DatabaseError, e.text());
        }
    }

    // 5) 配额终检（beginUpload 后用户可能又完成了其他上传）
    if (newUsed > quotaBytes) {
        rollbackTransaction(d);
        return RepoResult::make(RepoResult::QuotaExceeded, QStringLiteral("配额不足"));
    }
    {
        QSqlQuery u(d);
        u.prepare(QStringLiteral("UPDATE users SET used_bytes = ? WHERE id = ?"));
        u.addBindValue(qlonglong(newUsed));
        u.addBindValue(ownerId);
        if (!u.exec()) {
            const QString err = u.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
    }

    // 6) 上传会话迁移到完成态（version 乐观锁 + 旧 version 条件更新）
    {
        QSqlQuery u(d);
        u.prepare(QStringLiteral(
            "UPDATE upload_sessions SET state = ?, result_blob_id = ?, result_file_id = ?, result_name = ?, "
            "version = version + 1, updated_at = ? WHERE transfer_id = ? AND owner_id = ? AND version = ? AND state = ?"));
        u.addBindValue(kUploadStateCompleted);
        u.addBindValue(blobId);
        u.addBindValue(fileId);
        u.addBindValue(finalName);
        u.addBindValue(qlonglong(nowMs));
        u.addBindValue(transferId);
        u.addBindValue(ownerId);
        u.addBindValue(expectedVersion);
        u.addBindValue(kUploadStateActive);
        if (!u.exec()) {
            const QString err = u.lastError().text();
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::DatabaseError, err);
        }
        if (u.numRowsAffected() != 1) {
            rollbackTransaction(d);
            return RepoResult::make(RepoResult::StaleVersion, QStringLiteral("finalize 乐观锁冲突"));
        }
    }

    QString commitErr;
    if (!commitTransaction(d, &commitErr)) {
        return RepoResult::make(RepoResult::DatabaseError, commitErr);
    }

    if (blobIdOut) *blobIdOut = blobId;
    if (fileIdOut) *fileIdOut = fileId;
    if (resultNameOut) *resultNameOut = finalName;
    return RepoResult::make(RepoResult::Ok);
}

/* ----------------------------------- 查询 ---------------------------------- */

RepoResult MetadataRepository::findBlobByHash(const QByteArray &sha256, qint64 sizeBytes, BlobRecord *out)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT id, sha256, size_bytes, storage_key FROM blobs WHERE sha256 = ? AND size_bytes = ?"));
    q.addBindValue(sha256);
    q.addBindValue(qlonglong(sizeBytes));
    if (!q.exec()) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (!q.next()) {
        return RepoResult::make(RepoResult::NotFound, QStringLiteral("blob 不存在"));
    }
    if (out) {
        out->id = colBytes(q, 0);
        out->sha256 = colBytes(q, 1);
        out->sizeBytes = colI64(q, 2);
        out->storageKey = colStr(q, 3);
    }
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::findFileEntry(int ownerId, const QByteArray &parentId, const QByteArray &nameKey,
                                             FileEntryRecord *out)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral(
        "SELECT id, owner_id, parent_id, name, name_key, blob_id, size_bytes "
        "FROM file_entries WHERE owner_id = ? AND parent_id = ? AND name_key = ?"));
    q.addBindValue(ownerId);
    q.addBindValue(parentId);
    q.addBindValue(nameKey);
    if (!q.exec()) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (!q.next()) {
        return RepoResult::make(RepoResult::NotFound, QStringLiteral("文件条目不存在"));
    }
    if (out) {
        out->id = colBytes(q, 0);
        out->ownerId = colInt(q, 1);
        out->parentId = colBytes(q, 2);
        out->name = colStr(q, 3);
        out->nameKey = colBytes(q, 4);
        out->blobId = colBytes(q, 5);
        out->sizeBytes = colI64(q, 6);
    }
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::listReferencedStorageKeys(QStringList *keysOut)
{
    QSqlQuery q(db());
    if (!q.exec(QStringLiteral("SELECT DISTINCT storage_key FROM blobs WHERE status = 1"))) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    QStringList keys;
    while (q.next()) {
        keys.append(q.value(0).toString());
    }
    if (keysOut) *keysOut = keys;
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::countBlobsByHash(const QByteArray &sha256, qint64 sizeBytes, int *countOut)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM blobs WHERE sha256 = ? AND size_bytes = ?"));
    q.addBindValue(sha256);
    q.addBindValue(qlonglong(sizeBytes));
    if (!q.exec() || !q.next()) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (countOut) *countOut = colInt(q, 0);
    return RepoResult::make(RepoResult::Ok);
}

RepoResult MetadataRepository::userUsedBytes(int userId, qint64 *usedOut)
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT used_bytes FROM users WHERE id = ?"));
    q.addBindValue(userId);
    if (!q.exec()) {
        return RepoResult::make(RepoResult::DatabaseError, q.lastError().text());
    }
    if (!q.next()) {
        return RepoResult::make(RepoResult::NotFound, QStringLiteral("用户不存在"));
    }
    if (usedOut) *usedOut = colI64(q, 0);
    return RepoResult::make(RepoResult::Ok);
}

} // namespace designcore