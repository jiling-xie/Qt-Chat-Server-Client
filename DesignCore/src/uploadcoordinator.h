#ifndef DESIGNCORE_UPLOADCOORDINATOR_H
#define DESIGNCORE_UPLOADCOORDINATOR_H

#include "progress.h"
#include "storage.h"

#include <QHash>
#include <QString>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace designcore {

/*
 * 服务端上传协调器（对应设计文档 13.1 / 13.2 / 21.1）：
 *   - 所有“上传状态”（accepted/durable/epoch）只由唯一的 owner 线程修改，
 *     不需要给每个上传对象加互斥锁；
 *   - 需要磁盘 IO 的 checkpoint 提交给 StorageExecutor，worker 完成后把结果
 *     放进完成队列并 notify；
 *   - owner 线程下一次 pumpCompletions() 时统一应用结果：
 *     捕获的 epoch 已过期（断线/接管/取消推进了 epoch）就丢弃旧结果。
 */
class UploadCoordinator
{
public:
    explicit UploadCoordinator(StorageExecutor &executor);

    bool createTransfer(const QString &id, qint64 totalSize,
                        qint64 checkpointBytes = 16 * 1024 * 1024);
    bool acceptChunk(const QString &id, qint64 offset, int length, qint64 nowMs = -1);
    bool needsCheckpoint(const QString &id, qint64 nowMs = -1) const;

    // 捕获当前 epoch + acceptedOffset，把“flush + 写 checkpoint”交给存储线程池。
    bool submitCheckpoint(const QString &id);

    // 模拟断线/恢复接管：推进 epoch，accepted 回退到 durable。
    bool simulateDisconnect(const QString &id);

    // owner 线程等待至少一个存储任务完成（带超时）。
    bool waitForCompletion(int timeoutMs);

    // 只由 owner 线程调用：应用完成队列中的结果，返回真正生效的数量。
    int pumpCompletions();

    ProgressSnapshot snapshot(const QString &id) const;
    int staleDropped() const { return m_staleDropped; }

private:
    struct Transfer
    {
        ProgressTracker tracker;
    };

    struct Completion
    {
        QString id;
        quint64 epoch = 0;
        qint64 durableCandidate = 0;
        bool ok = false;
    };

    StorageExecutor &m_executor;
    QHash<QString, Transfer> m_transfers; // 仅 owner 线程访问
    mutable std::mutex m_mutex;           // 只保护完成队列
    std::condition_variable m_cv;
    std::deque<Completion> m_completions;
    int m_staleDropped = 0;
};

} // namespace designcore

#endif // DESIGNCORE_UPLOADCOORDINATOR_H