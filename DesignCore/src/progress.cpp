#include "progress.h"

namespace designcore {

/* ------------------------------ ProgressTracker ---------------------------- */

ProgressTracker::ProgressTracker(qint64 totalSize, qint64 checkpointBytes, qint64 checkpointIntervalMs)
    : m_totalSize(totalSize)
    , m_checkpointBytes(checkpointBytes)
    , m_checkpointIntervalMs(checkpointIntervalMs)
{
}

void ProgressTracker::reset(qint64 totalSize, qint64 checkpointBytes, qint64 checkpointIntervalMs)
{
    m_totalSize = totalSize;
    m_checkpointBytes = checkpointBytes;
    m_checkpointIntervalMs = checkpointIntervalMs;
    m_acceptedOffset = 0;
    m_durableOffset = 0;
    m_epoch = 0;
    m_bytesSinceCheckpoint = 0;
    m_lastCheckpointMs = -1;
}

bool ProgressTracker::acceptChunk(qint64 offset, int length, qint64 nowMs)
{
    if (length <= 0 || offset < 0 || offset + length > m_totalSize) {
        return false;
    }
    // 不允许越过当前 acceptedOffset 跳跃（不支持的乱序 / 非法跳写）
    if (offset > m_acceptedOffset) {
        return false;
    }

    if (nowMs >= 0 && m_lastCheckpointMs < 0) {
        m_lastCheckpointMs = nowMs;
    }

    const qint64 end = offset + length;
    if (end > m_acceptedOffset) {
        // 只把真正新增的字节计入 checkpoint 阈值
        m_bytesSinceCheckpoint += (end - m_acceptedOffset);
        m_acceptedOffset = end;
    }
    // end <= acceptedOffset 属于已接收区间的重传：幂等接受，不推进进度
    return true;
}

bool ProgressTracker::needsCheckpoint(qint64 nowMs) const
{
    if (m_bytesSinceCheckpoint >= m_checkpointBytes) {
        return true;
    }
    if (nowMs >= 0 && m_lastCheckpointMs >= 0 && m_checkpointIntervalMs > 0
        && nowMs - m_lastCheckpointMs >= m_checkpointIntervalMs) {
        return true;
    }
    return false;
}

bool ProgressTracker::applyCheckpointResult(quint64 capturedEpoch, qint64 durableCandidate, qint64 nowMs)
{
    if (capturedEpoch != m_epoch) {
        // 旧 epoch 的异步回调：不能覆盖新恢复阶段
        return false;
    }
    if (durableCandidate > m_acceptedOffset) {
        durableCandidate = m_acceptedOffset; // durable 不能越过 accepted
    }
    if (durableCandidate > m_durableOffset) {
        m_durableOffset = durableCandidate; // durableOffset 只能单调向前
    }
    m_bytesSinceCheckpoint = 0;
    if (nowMs >= 0) {
        m_lastCheckpointMs = nowMs;
    }
    return true;
}

quint64 ProgressTracker::beginNewEpoch()
{
    ++m_epoch;
    // 未持久化的进度回退到 durable：断线恢复时从 durableOffset 重传
    m_acceptedOffset = m_durableOffset;
    m_bytesSinceCheckpoint = 0;
    return m_epoch;
}

ProgressSnapshot ProgressTracker::snapshot() const
{
    ProgressSnapshot s;
    s.acceptedOffset = m_acceptedOffset;
    s.durableOffset = m_durableOffset;
    s.epoch = m_epoch;
    s.totalSize = m_totalSize;
    s.complete = complete();
    return s;
}

/* -------------------------------- CreditWindow ----------------------------- */

CreditWindow::CreditWindow(qint64 initialBytes)
    : m_credit(initialBytes > 0 ? initialBytes : 0)
{
}

void CreditWindow::grant(qint64 bytes)
{
    if (bytes > 0) m_credit += bytes;
}

bool CreditWindow::consume(qint64 bytes)
{
    if (bytes <= 0 || bytes > m_credit) return false;
    m_credit -= bytes;
    return true;
}

void CreditWindow::returnCredit(qint64 bytes)
{
    if (bytes > 0) m_credit += bytes;
}

} // namespace designcore