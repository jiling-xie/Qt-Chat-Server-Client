#include "security.h"

#include <QCryptographicHash>
#include <QtNetwork/qpassworddigestor.h>
#include <QRandomGenerator>

namespace designcore {

QByteArray randomBytes(int n)
{
    QByteArray out(n, Qt::Uninitialized);
    QRandomGenerator *rng = QRandomGenerator::system();
    for (int i = 0; i < n; i += 4) {
        const quint32 v = rng->generate();
        for (int j = 0; j < 4 && i + j < n; ++j) {
            out[i + j] = char((v >> (8 * j)) & 0xFF);
        }
    }
    return out;
}

QByteArray sha256(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

bool constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

/* ------------------------------ PasswordHasher ----------------------------- */

QByteArray PasswordHasher::derive(const QByteArray &passwordUtf8, const QByteArray &salt, int iterations)
{
    // PBKDF2 故意设计得慢，用来提高离线暴力猜测的成本；不能放在 Qt 网络事件循环里同步执行。
    return QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha256,
                                              passwordUtf8,
                                              salt,
                                              iterations,
                                              32);
}

PasswordRecord PasswordHasher::hash(const QString &password, int iterations)
{
    PasswordRecord rec;
    rec.salt = randomBytes(16);
    rec.iterations = iterations;
    rec.key = derive(password.toUtf8(), rec.salt, iterations);
    return rec;
}

bool PasswordHasher::verify(const QString &password, const PasswordRecord &record)
{
    if (record.salt.size() != 16 || record.key.size() != 32 || record.iterations <= 0) {
        return false;
    }
    const QByteArray candidate = derive(password.toUtf8(), record.salt, record.iterations);
    return constantTimeEquals(candidate, record.key);
}

/* ------------------------------- SessionStore ------------------------------ */

QByteArray SessionStore::createSession(int userId, qint64 nowMs, qint64 ttlMs)
{
    const QByteArray token = randomBytes(32);
    Session s;
    s.userId = userId;
    s.expiresAtMs = nowMs + ttlMs;
    m_sessions.insert(sha256(token), s);
    return token; // 原始 token 只在这一次返回给客户端，服务端不落原始值
}

bool SessionStore::verifyToken(const QByteArray &token, qint64 nowMs, int *userIdOut) const
{
    const QHash<QByteArray, Session>::const_iterator it = m_sessions.constFind(sha256(token));
    if (it == m_sessions.constEnd()) return false;
    const Session &s = it.value();
    if (s.revoked) return false;
    if (s.expiresAtMs > 0 && nowMs > s.expiresAtMs) return false;
    if (userIdOut) *userIdOut = s.userId;
    return true;
}

bool SessionStore::revoke(const QByteArray &token)
{
    QHash<QByteArray, Session>::iterator it = m_sessions.find(sha256(token));
    if (it == m_sessions.end()) return false;
    it.value().revoked = true;
    return true;
}

bool SessionStore::bindChannel(const QByteArray &token, qint64 nowMs, int connId, bool dataChannel)
{
    QHash<QByteArray, Session>::iterator it = m_sessions.find(sha256(token));
    if (it == m_sessions.end()) return false;
    Session &s = it.value();
    if (s.revoked) return false;
    if (s.expiresAtMs > 0 && nowMs > s.expiresAtMs) return false;

    if (dataChannel) {
        // 数据通道必须绑定到同一登录会话；控制通道未绑定则拒绝
        if (s.controlConnId < 0) return false;
        s.dataConnId = connId;
    } else {
        s.controlConnId = connId;
    }
    return true;
}

bool SessionStore::isChannelBound(const QByteArray &token, int connId, bool dataChannel) const
{
    const QHash<QByteArray, Session>::const_iterator it = m_sessions.constFind(sha256(token));
    if (it == m_sessions.constEnd()) return false;
    const Session &s = it.value();
    if (s.revoked) return false;
    return dataChannel ? (s.dataConnId == connId) : (s.controlConnId == connId);
}

} // namespace designcore