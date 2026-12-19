#include "proofservice.h"
#include "security.h"

#include <QCryptographicHash>
#include <QFile>
#include <QRandomGenerator>

namespace designcore {

namespace {

void appendU64BE(QByteArray &out, quint64 v)
{
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.append(char((v >> shift) & 0xFF));
    }
}

} // namespace

ProofService::ProofService(qint64 ttlMs, qint64 minFileSize, int rangeCount, int rangeLength)
    : m_ttlMs(ttlMs)
    , m_minFileSize(minFileSize)
    , m_rangeCount(rangeCount)
    , m_rangeLength(rangeLength)
{
}

QByteArray ProofService::digestForRange(const QByteArray &nonce, const ByteRange &range,
                                        const QByteArray &bytes)
{
    QByteArray input = nonce;
    appendU64BE(input, range.offset);
    input.append(bytes);

    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(input);
    return h.result();
}

bool ProofService::createChallenge(int userId, quint64 fileSize, qint64 nowMs,
                                   ProofChallenge *out, QString *error)
{
    if (fileSize < quint64(m_minFileSize)) {
        // 文档 6.4：较小的跨用户文件直接走完整上传，不触发固定挑战开销
        if (error) *error = QStringLiteral("文件太小，不触发持有证明，直接完整上传");
        return false;
    }
    if (fileSize > quint64(0x7FFFFFFFFFFFFFFFULL)) {
        if (error) *error = QStringLiteral("文件尺寸超出范围");
        return false;
    }
    const quint32 rangeLen = quint32(qMin<quint64>(quint64(m_rangeLength), fileSize));
    const quint64 maxOffset = fileSize - rangeLen;

    ProofChallenge c;
    c.proofId = randomBytes(16);
    c.nonce = randomBytes(32);
    c.userId = userId;
    c.expiresAtMs = nowMs + m_ttlMs;

    QRandomGenerator *rng = QRandomGenerator::system();
    for (int i = 0; i < m_rangeCount; ++i) {
        ByteRange r;
        r.offset = (maxOffset == 0) ? 0 : (rng->generate64() % (maxOffset + 1));
        r.length = rangeLen;
        c.ranges.append(r);
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        Entry e;
        e.challenge = c;
        e.consumed = false;
        m_entries.insert(c.proofId, e);
    }

    if (out) *out = c;
    return true;
}

bool ProofService::computeAnswer(const QString &localFilePath, const ProofChallenge &challenge,
                                 ProofAnswer *out, QString *error)
{
    QFile f(localFilePath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法打开本地文件");
        return false;
    }

    ProofAnswer ans;
    ans.proofId = challenge.proofId;
    for (int i = 0; i < challenge.ranges.size(); ++i) {
        const ByteRange &r = challenge.ranges.at(i);
        if (!f.seek(qint64(r.offset))) {
            if (error) *error = QStringLiteral("定位文件区间失败");
            return false;
        }
        const QByteArray bytes = f.read(qint64(r.length));
        if (bytes.size() != int(r.length)) {
            if (error) *error = QStringLiteral("读取文件区间长度不足");
            return false;
        }
        ans.rangeDigests.append(digestForRange(challenge.nonce, r, bytes));
    }

    if (out) *out = ans;
    return true;
}

bool ProofService::verifyAnswer(const ProofAnswer &answer, int userId, qint64 nowMs,
                                const QString &serverBlobPath, QString *error)
{
    ProofChallenge c;
    {
        // 锁内只做共享状态的快速检查并一次性消费，磁盘读取和摘要计算放在锁外
        std::lock_guard<std::mutex> lock(m_mutex);
        QHash<QByteArray, Entry>::iterator it = m_entries.find(answer.proofId);
        if (it == m_entries.end()) {
            if (error) *error = QStringLiteral("挑战不存在");
            return false;
        }
        Entry &e = it.value();
        if (e.consumed) {
            if (error) *error = QStringLiteral("挑战已消费（一次性）");
            return false;
        }
        if (e.challenge.userId != userId) {
            if (error) *error = QStringLiteral("挑战不属于当前用户");
            return false;
        }
        if (nowMs > e.challenge.expiresAtMs) {
            e.consumed = true;
            if (error) *error = QStringLiteral("挑战已过期");
            return false;
        }
        e.consumed = true; // 第一次验证后就失效，防止重放和并发双用
        c = e.challenge;
    }

    if (answer.rangeDigests.size() != c.ranges.size()) {
        if (error) *error = QStringLiteral("证明答案数量不匹配");
        return false;
    }

    QFile blob(serverBlobPath);
    if (!blob.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("服务端 blob 无法读取");
        return false;
    }

    for (int i = 0; i < c.ranges.size(); ++i) {
        const ByteRange &r = c.ranges.at(i);
        if (!blob.seek(qint64(r.offset))) {
            if (error) *error = QStringLiteral("服务端 blob 定位失败");
            return false;
        }
        const QByteArray bytes = blob.read(qint64(r.length));
        if (bytes.size() != int(r.length)) {
            if (error) *error = QStringLiteral("服务端 blob 长度不足");
            return false;
        }
        const QByteArray expect = digestForRange(c.nonce, r, bytes);
        if (!constantTimeEquals(expect, answer.rangeDigests.at(i))) {
            if (error) *error = QStringLiteral("持有证明校验失败");
            return false;
        }
    }
    return true;
}

} // namespace designcore