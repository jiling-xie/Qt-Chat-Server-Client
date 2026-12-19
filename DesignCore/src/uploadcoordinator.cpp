#include "uploadcoordinator.h"

#include <chrono>

namespace designcore {

UploadCoordinator::UploadCoordinator(StorageExecutor &executor)
    : m_executor(executor)
{
}

bool UploadCoordinator::createTransfer(const QString &id, qint64 totalSize, qint64 checkpointBytes)
{
    if (m_transfers.contains(id)) return false;
    Transfer t;
    t.tracker.reset(totalSize, checkpointBytes);
    m_transfers.insert(id, t);
    return true;
}

bool UploadCoordinator::acceptChunk(const QString &id, qint64 offset, int length, qint64 nowMs)
{
    QHash<QString, Transfer>::iterator it = m_transfers.find(id);
    if (it == m_transfers.end()) return false;
    return it.value().tracker.acceptChunk(offset, length, nowMs);
}

bool UploadCoordinator::needsCheckpoint(const QString &id, qint64 nowMs) const
{
    QHash<QString, Transfer>::const_iterator it = m_transfers.constFind(id);
    if (it == m_transfers.constEnd()) return false;
    return it.value().tracker.needsCheckpoint(nowMs);
}

bool UploadCoordinator::submitCheckpoint(const QString &id)
{
    QHash<QString, Transfer>::iterator it = m_transfers.find(id);
    if (it == m_transfers.end()) return false;

    const quint64 capturedEpoch = it.value().tracker.epoch();
    const qint64 accepted = it.value().tracker.snapshot().acceptedOffset;

    return m_executor.submit(id.toUtf8(), [this, id, capturedEpoch, accepted]() {
        // 模拟 storage worker：把 accepted 区间写入 staging 并 fsync 成功后得到 durableCandidate。
        // 真实实现这里会调用 BlobStore::writeStaging / syncStaging。
        Completion c;
        c.id = id;
        c.epoch = capturedEpoch;
        c.durableCandidate = accepted;
        c.ok = true;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_completions.push_back(c);
        }
        m_cv.notify_one();
    });
}

bool UploadCoordinator::simulateDisconnect(const QString &id)
{
    QHash<QString, Transfer>::iterator it = m_transfers.find(id);
    if (it == m_transfers.end()) return false;
    it.value().tracker.beginNewEpoch();
    return true;
}

bool UploadCoordinator::waitForCompletion(int timeoutMs)
{
    std::unique_lock<std::mutex> lock(m_mutex);
    if (!m_completions.empty()) return true;
    return m_cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                         [this]() { return !m_completions.empty(); });
}

int UploadCoordinator::pumpCompletions()
{
    std::deque<Completion> local;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        local.swap(m_completions);
    }

    int applied = 0;
    for (std::deque<Completion>::const_iterator c = local.begin(); c != local.end(); ++c) {
        QHash<QString, Transfer>::iterator it = m_transfers.find(c->id);
        if (it == m_transfers.end() || !c->ok) continue;

        if (it.value().tracker.applyCheckpointResult(c->epoch, c->durableCandidate)) {
            ++applied;
        } else {
            // 旧 epoch 的异步结果晚到：丢弃，不能覆盖新恢复阶段的进度
            ++m_staleDropped;
        }
    }
    return applied;
}

ProgressSnapshot UploadCoordinator::snapshot(const QString &id) const
{
    QHash<QString, Transfer>::const_iterator it = m_transfers.constFind(id);
    if (it == m_transfers.constEnd()) return ProgressSnapshot();
    return it.value().tracker.snapshot();
}

} // namespace designcore