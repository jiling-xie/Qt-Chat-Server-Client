#include "uploadtask.h"
#include "client.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <QThreadPool>

#include <string.h>

namespace {

QBitArray bitsFromBytes(const QByteArray& raw, int total)
{
    QBitArray bits(total);
    const int need = (total + 7) / 8;
    if (raw.size() < need) return bits;
    for (int i = 0; i < total; ++i) {
        bits.setBit(i, (raw.at(i / 8) >> (i % 8)) & 1);
    }
    return bits;
}

QByteArray bytesFromBits(const QBitArray& bits)
{
    QByteArray raw((bits.size() + 7) / 8, '\0');
    for (int i = 0; i < bits.size(); ++i) {
        if (bits.testBit(i)) raw[i / 8] = char(raw.at(i / 8) | (1 << (i % 8)));
    }
    return raw;
}

} // namespace

/* ------------------------------ HashTask ------------------------------ */

HashTask::HashTask(const QString& path)
    : m_path(path)
{
}

void HashTask::run()
{
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit hashFailed("打开文件失败，无法计算指纹");
        return;
    }

    QCryptographicHash sha(QCryptographicHash::Sha256);
    QByteArray buf(1024 * 1024, Qt::Uninitialized);
    while (true) {
        const qint64 n = file.read(buf.data(), buf.size());
        if (n < 0) {
            emit hashFailed("读取文件失败，无法计算指纹");
            return;
        }
        if (n == 0) break;
        sha.addData(buf.constData(), int(n));
    }
    file.close();

    emit hashReady(QString::fromLatin1(sha.result().toHex()));
}

/* ------------------------------ ShardTask ------------------------------ */

ShardTask::ShardTask(const QString& path, qint64 offset, int len, qint64 uploadId, int seq)
    : m_path(path), m_offset(offset), m_len(len), m_uploadId(uploadId), m_seq(seq)
{
}

void ShardTask::run()
{
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(m_offset)) {
        emit shardFailed(m_seq);
        return;
    }

    QByteArray buf(m_len, Qt::Uninitialized);
    int got = 0;
    while (got < m_len) {
        const qint64 n = file.read(buf.data() + got, m_len - got);
        if (n <= 0) {
            emit shardFailed(m_seq);
            return;
        }
        got += int(n);
    }
    file.close();

    PDU* pdu = mkPDU(uint(m_len));
    pdu->uiType = ENUM_TYPE_UPLOAD_CHUNK_REQUEST;
    pduWriteInt64(pdu->caData, m_uploadId);
    pduWriteInt(pdu->caData + 8, m_seq);
    pduWriteInt64(pdu->caData + 12, m_offset);
    memcpy(pdu->caMsg, buf.constData(), size_t(m_len));

    emit chunkReady(pdu);
}

/* ----------------------------- UploadTask ----------------------------- */

UploadTask::UploadTask(const QString& localPath, const QString& remoteDir, QObject* parent)
    : QObject(parent), m_localPath(localPath), m_remoteDir(remoteDir)
{
    QFileInfo info(localPath);
    m_fileSize = info.size();
    m_fileName = info.fileName();

    m_pool.setMaxThreadCount(UPLOAD_CONCURRENCY);

    connect(this, &UploadTask::sendPdu,
            &Client::getInstance(), &Client::sendMsg,
            Qt::QueuedConnection);
}

UploadTask::~UploadTask()
{
    clearTasks();
}

void UploadTask::clearTasks()
{
    m_pool.waitForDone();
    qDeleteAll(m_tasks);
    m_tasks.clear();
}

void UploadTask::start()
{
    HashTask* task = new HashTask(m_localPath);
    task->setAutoDelete(false);
    m_tasks.append(task);
    connect(task, &HashTask::hashReady, this, &UploadTask::onHashReady, Qt::QueuedConnection);
    connect(task, &HashTask::hashFailed, this, &UploadTask::onHashFailed, Qt::QueuedConnection);
    m_pool.start(task);

    emit progressChanged(0, 0, m_fileSize);
}

void UploadTask::onHashReady(const QString& hex)
{
    m_hashHex = hex;
    sendCheckRequest();
}

void UploadTask::onHashFailed(const QString& msg)
{
    abort(msg);
}

void UploadTask::sendCheckRequest()
{
    // 服务端要按完整路径拆出「目录 + 文件名」
    const QByteArray path = QString("%1/%2").arg(m_remoteDir).arg(m_fileName).toUtf8();
    PDU* pdu = mkPDU(uint(12 + path.size()));
    pdu->uiType = ENUM_TYPE_CHECK_FILE_REQUEST;

    const QByteArray hex = m_hashHex.toLatin1();
    memcpy(pdu->caData, hex.constData(), qMin(hex.size(), SHA256_HEX_LEN));

    pduWriteInt64(pdu->caMsg, m_fileSize);
    pduWriteInt(pdu->caMsg + 8, path.size());
    memcpy(pdu->caMsg + 12, path.constData(), size_t(path.size()));

    emit sendPdu(pdu);
}

void UploadTask::handlePdu(PDU* pdu)
{
    switch (pdu->uiType) {
    case ENUM_TYPE_CHECK_FILE_REPOND: {
        const int result = pduReadInt(pdu->caData);
        const qint64 id = pduReadInt64(pdu->caData + 4);
        const int chunkSize = pduReadInt(pdu->caData + 12);
        const int totalChunks = pduReadInt(pdu->caData + 16);
        const QByteArray bitmap(pdu->caMsg, int(pdu->uiMsgLen));
        applyCheckResult(result, id, chunkSize, totalChunks, bitmap);
        break;
    }
    case ENUM_TYPE_UPLOAD_CHUNK_REPOND: {
        const int seq = pduReadInt(pdu->caData);
        const int result = pduReadInt(pdu->caData + 4);
        onChunkRespond(seq, result);
        break;
    }
    case ENUM_TYPE_UPLOAD_DONE_REPOND:
        onDone(pduReadInt(pdu->caData));
        break;
    case ENUM_TYPE_UPLOAD_PROGRESS_FORWARD: {
        const qint64 id = pduReadInt64(pdu->caData);
        const int percent = pduReadInt(pdu->caData + 8);
        const int status = pduReadInt(pdu->caData + 12);
        if (id != m_uploadId) break;
        emit progressChanged(percent, m_fileSize * percent / 100, m_fileSize);
        if (status == 1) {
            m_active = false;
            emit finished("共享传输已完成，文件已保存");
        }
        break;
    }
    case ENUM_TYPE_UPLOAD_TAKEOVER_FORWARD: {
        const qint64 id = pduReadInt64(pdu->caData);
        const int chunkSize = pduReadInt(pdu->caData + 8);
        const int totalChunks = pduReadInt(pdu->caData + 12);
        const qint64 size = pduReadInt64(pdu->caData + 16);
        const QByteArray bitmap(pdu->caMsg, int(pdu->uiMsgLen));
        applyTakeover(id, chunkSize, totalChunks, size, bitmap);
        break;
    }
    default:
        break;
    }
}

void UploadTask::applyCheckResult(int result, qint64 uploadId, int chunkSize,
                                  int totalChunks, const QByteArray& bitmap)
{
    m_uploadId = uploadId;

    if (result == CHECK_RESULT_SECOND) {
        m_active = false;
        emit progressChanged(100, m_fileSize, m_fileSize);
        emit finished("秒传成功，服务器上已存在相同文件");
        return;
    }
    if (result == CHECK_RESULT_FAILED) {
        abort("服务器拒绝上传：目标目录不合法或不可写");
        return;
    }

    m_chunkSize = (chunkSize > 0) ? chunkSize : UPLOAD_CHUNK_SIZE;
    m_totalChunks = totalChunks;
    m_bitmap = bitsFromBytes(bitmap, totalChunks);
    m_doneBytes = 0;
    for (int i = 0; i < m_totalChunks; ++i) {
        if (m_bitmap.testBit(i)) m_doneBytes += chunkLength(i);
    }
    refreshProgress();

    if (result == CHECK_RESULT_SHARING) {
        m_sharing = true;
        qDebug() << "同一文件已有用户在上传，挂为观察者" << uploadId;
        return;
    }

    m_sharing = false;
    m_nextSeq = 0;
    scheduleShards();
}

void UploadTask::applyTakeover(qint64 uploadId, int chunkSize, int totalChunks,
                               qint64 fileSize, const QByteArray& bitmap)
{
    // 原上传者退出，服务器把任务移交给当前客户端：按位图继续补片
    m_uploadId = uploadId;
    m_chunkSize = (chunkSize > 0) ? chunkSize : UPLOAD_CHUNK_SIZE;
    m_totalChunks = totalChunks;
    m_bitmap = bitsFromBytes(bitmap, totalChunks);
    m_doneBytes = 0;
    for (int i = 0; i < m_totalChunks; ++i) {
        if (m_bitmap.testBit(i)) m_doneBytes += chunkLength(i);
    }
    if (fileSize > 0) m_fileSize = fileSize;
    m_sharing = false;
    m_nextSeq = 0;
    refreshProgress();
    scheduleShards();
}

qint64 UploadTask::chunkLength(int seq) const
{
    if (seq < m_totalChunks - 1) return m_chunkSize;
    const qint64 rest = m_fileSize - qint64(m_totalChunks - 1) * m_chunkSize;
    return rest > 0 ? rest : 0;
}

void UploadTask::scheduleShards()
{
    while (m_active && !m_sharing && m_inflight < UPLOAD_CONCURRENCY) {
        int seq = -1;
        if (!m_retryQueue.isEmpty()) {
            seq = m_retryQueue.dequeue();
        } else {
            while (m_nextSeq < m_totalChunks && m_bitmap.testBit(m_nextSeq)) ++m_nextSeq;
            if (m_nextSeq >= m_totalChunks) break;
            seq = m_nextSeq++;
        }

        const qint64 offset = qint64(seq) * m_chunkSize;
        const int len = int(chunkLength(seq));
        if (len <= 0) continue;

        ShardTask* task = new ShardTask(m_localPath, offset, len, m_uploadId, seq);
        task->setAutoDelete(false);
        m_tasks.append(task);
        connect(task, &ShardTask::chunkReady, this, &UploadTask::onChunkReady, Qt::QueuedConnection);
        connect(task, &ShardTask::shardFailed, this, &UploadTask::onShardFailed, Qt::QueuedConnection);
        ++m_inflight;
        m_pool.start(task);
    }
}

void UploadTask::onChunkReady(PDU* pdu)
{
    emit sendPdu(pdu);
}

void UploadTask::onShardFailed(int seq)
{
    --m_inflight;
    if (++m_retryCount[seq] <= 3) {
        m_retryQueue.enqueue(seq);
        qDebug() << "分片读取失败，准备重试" << seq;
    } else {
        abort(QString("第 %1 片读取失败，已重试 3 次").arg(seq));
        return;
    }
    scheduleShards();
}

void UploadTask::onChunkRespond(int seq, int result)
{
    --m_inflight;
    if (result == 0) {
        if (!m_bitmap.testBit(seq)) {
            m_bitmap.setBit(seq);
            m_doneBytes += chunkLength(seq);
        }
    } else {
        if (++m_retryCount[seq] <= 3) {
            m_retryQueue.enqueue(seq);
            qDebug() << "分片上传失败，准备重试" << seq;
        } else {
            abort(QString("第 %1 片上传失败，已重试 3 次").arg(seq));
            return;
        }
    }
    refreshProgress();
    scheduleShards();
}

void UploadTask::refreshProgress()
{
    int percent = 100;
    if (m_fileSize > 0) percent = int(m_doneBytes * 100 / m_fileSize);
    if (percent > 100) percent = 100;
    emit progressChanged(percent, m_doneBytes, m_fileSize);
}

void UploadTask::onDone(int result)
{
    if (result == 1) {
        m_active = false;
        emit progressChanged(100, m_fileSize, m_fileSize);
        emit finished("上传成功");
    } else {
        abort("服务器校验失败，文件未保存");
    }
}

void UploadTask::cancel()
{
    if (!m_active) return;
    m_active = false;

    if (m_uploadId != 0) {
        PDU* pdu = mkPDU();
        pdu->uiType = ENUM_TYPE_UPLOAD_CANCEL_REQUEST;
        pduWriteInt64(pdu->caData, m_uploadId);
        emit sendPdu(pdu);
    }
    emit failed("已取消上传");
}

void UploadTask::abort(const QString& msg)
{
    if (!m_active) return;
    m_active = false;
    emit failed(msg);
}
