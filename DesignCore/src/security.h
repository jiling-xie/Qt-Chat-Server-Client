#ifndef DESIGNCORE_SECURITY_H
#define DESIGNCORE_SECURITY_H

#include <QByteArray>
#include <QHash>
#include <QString>

namespace designcore {

QByteArray randomBytes(int n);
QByteArray sha256(const QByteArray &data);
bool constantTimeEquals(const QByteArray &a, const QByteArray &b);

/*
 * 密码记录（对应设计文档 6.1 / 附录 A.4）：
 * 不保存明文密码，只保存 PBKDF2-HMAC-SHA256 的盐、迭代次数和派生结果。
 * iterations 单独存库，便于以后提高计算成本。
 */
struct PasswordRecord
{
    QByteArray salt;   // 16 字节随机盐
    int iterations = 0;
    QByteArray key;    // 32 字节派生结果
};

class PasswordHasher
{
public:
    static PasswordRecord hash(const QString &password, int iterations = 120000);
    static bool verify(const QString &password, const PasswordRecord &record);
    static QByteArray derive(const QByteArray &passwordUtf8, const QByteArray &salt, int iterations);
};

/*
 * 会话与通道绑定（对应设计文档 6.1 / 6.2 / 4.5）：
 * token 是 32 字节随机值，只把 SHA-256(token) 放进会话表；
 * 数据通道必须拿同一个 token 做 DATA_BIND，才能发送分片。
 */
class SessionStore
{
public:
    struct Session
    {
        int userId = -1;
        qint64 expiresAtMs = 0;
        bool revoked = false;
        int controlConnId = -1;
        int dataConnId = -1;
    };

    QByteArray createSession(int userId, qint64 nowMs, qint64 ttlMs);
    bool verifyToken(const QByteArray &token, qint64 nowMs, int *userIdOut = nullptr) const;
    bool revoke(const QByteArray &token);

    bool bindChannel(const QByteArray &token, qint64 nowMs, int connId, bool dataChannel);
    bool isChannelBound(const QByteArray &token, int connId, bool dataChannel) const;

    int sessionCount() const { return m_sessions.size(); }

private:
    QHash<QByteArray, Session> m_sessions; // key = sha256(token)
};

} // namespace designcore

#endif // DESIGNCORE_SECURITY_H