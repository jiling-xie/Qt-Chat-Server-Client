#ifndef DESIGNCORE_PROOFSERVICE_H
#define DESIGNCORE_PROOFSERVICE_H

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVector>
#include <mutex>

namespace designcore {

/*
 * 持有证明（对应设计文档 6.5 / 6.6 / 6.7）：
 * SHA-256 是内容指纹，不是“我拥有内容”的证明。跨用户复用已有 blob 前，
 * 服务端随机挑文件区间 + 一次性 nonce，要求客户端读取本地真实字节算出摘要。
 */
struct ByteRange
{
    quint64 offset = 0;
    quint32 length = 0;
};

struct ProofChallenge
{
    QByteArray proofId;  // 16 字节随机挑战 ID
    QByteArray nonce;    // 32 字节一次性随机数
    int userId = -1;     // 挑战绑定到哪个用户
    QVector<ByteRange> ranges;
    qint64 expiresAtMs = 0;
};

struct ProofAnswer
{
    QByteArray proofId;
    QVector<QByteArray> rangeDigests; // 每个区间一个 SHA-256(nonce || offset || bytes)
};

class ProofService
{
public:
    ProofService(qint64 ttlMs = 30000, qint64 minFileSize = 64 * 1024,
                 int rangeCount = 3, int rangeLength = 4096);

    // 服务端：为跨用户秒传创建挑战；文件太小时返回 false，调用方直接回退完整上传。
    bool createChallenge(int userId, quint64 fileSize, qint64 nowMs,
                         ProofChallenge *out, QString *error = nullptr);

    // 客户端：读取本地文件对应区间，计算证明答案。
    static bool computeAnswer(const QString &localFilePath, const ProofChallenge &challenge,
                              ProofAnswer *out, QString *error = nullptr);

    // 服务端：从自己保存的 blob 读取相同区间重新计算并比较。
    // 同时检查：是否本人、是否过期、是否已被消费（一次性）。
    bool verifyAnswer(const ProofAnswer &answer, int userId, qint64 nowMs,
                      const QString &serverBlobPath, QString *error = nullptr);

private:
    static QByteArray digestForRange(const QByteArray &nonce, const ByteRange &range,
                                     const QByteArray &bytes);

    struct Entry
    {
        ProofChallenge challenge;
        bool consumed = false;
    };

    qint64 m_ttlMs;
    qint64 m_minFileSize;
    int m_rangeCount;
    int m_rangeLength;
    std::mutex m_mutex; // 只保护挑战表里的共享状态，不包住磁盘读取和摘要计算
    QHash<QByteArray, Entry> m_entries;
};

} // namespace designcore

#endif // DESIGNCORE_PROOFSERVICE_H