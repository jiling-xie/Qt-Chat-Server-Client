#ifndef DESIGNCORE_PROGRESS_H
#define DESIGNCORE_PROGRESS_H

#include <QString>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace designcore {

struct ProgressSnapshot
{
    qint64 acceptedOffset = 0;
    qint64 durableOffset = 0;
    quint64 epoch = 0;
    qint64 totalSize = 0;
    bool complete = false;
};

/*
 * 两级进度 + epoch（对应设计文档 8 / 8.1 / 8.2）：
 *
 *   acceptedOffset：进程当前已经接收并处理到的位置（追求吞吐，可以先在内存推进）
 *   durableOffset ：已经 flush 进磁盘并写入数据库、崩溃后可以信任的位置
 *
 * 恢复时只能信任 durableOffset，不能信 acceptedOffset。
 * epoch 是服务端内存里的上传操作代数：断线/恢复/取消时推进，
 * 旧 epoch 的异步存储结果即使晚到也会被丢弃。
 */
class ProgressTracker
{
public:
    ProgressTracker(qint64 totalSize = 0,
                    qint64 checkpointBytes = 16 * 1024 * 1024,
                    qint64 checkpointIntervalMs = 2000);

    void reset(qint64 totalSize, qint64 checkpointBytes, qint64 checkpointIntervalMs = 2000);

    // 顺序模型：offset 不能越过 acceptedOffset；已接收区间的重传是幂等允许的。
    bool acceptChunk(qint64 offset, int length, qint64 nowMs = -1);

    // 是否达到 checkpoint 阈值（字节阈值或时间阈值）。
    bool needsCheckpoint(qint64 nowMs = -1) const;

    // 存储 worker 完成 fsync 后，由协调器在当前 epoch 下应用 checkpoint 结果。
    // 捕获的 epoch 与当前不一致时返回 false，表示旧结果被丢弃。
    bool applyCheckpointResult(quint64 capturedEpoch, qint64 durableCandidate, qint64 nowMs = -1);

    // 断线 / 恢复接管 / 取消：推进 epoch，未持久化的 accepted 回退到 durable。
    quint64 beginNewEpoch();

    qint64 recoverOffset() const { return m_durableOffset; }
    quint64 epoch() const { return m_epoch; }
    bool isEpochCurrent(quint64 epoch) const { return epoch == m_epoch; }
    bool complete() const { return m_totalSize > 0 && m_acceptedOffset >= m_totalSize; }
    ProgressSnapshot snapshot() const;

private:
    qint64 m_totalSize;
    qint64 m_checkpointBytes;
    qint64 m_checkpointIntervalMs;
    qint64 m_acceptedOffset = 0;
    qint64 m_durableOffset = 0;
    quint64 m_epoch = 0;
    qint64 m_bytesSinceCheckpoint = 0;
    qint64 m_lastCheckpointMs = -1;
};

/*
 * credit 流量控制窗口（对应设计文档 9 / 16.6）：
 * 服务端通过 ACK 告诉客户端“还能继续发送多少字节”，
 * 没有 credit 时客户端必须停发，防止接收缓存和队列被撑到 OOM。
 */
class CreditWindow
{
public:
    explicit CreditWindow(qint64 initialBytes = 0);

    void grant(qint64 bytes);
    bool consume(qint64 bytes);
    void returnCredit(qint64 bytes);
    qint64 available() const { return m_credit; }

private:
    qint64 m_credit = 0;
};

/*
 * 有界线程安全队列（对应设计文档 9 / 16.22 / 21.4）：
 * mutex 只保护队列和停止状态，push 满时返回 false（Overloaded），
 * worker 用 condition_variable 在队列为空时睡眠。
 */
template <typename T>
class BoundedQueue
{
public:
    explicit BoundedQueue(size_t capacity)
        : m_capacity(capacity)
    {
    }

    bool push(const T &item)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_closed || m_items.size() >= m_capacity) {
            return false;
        }
        m_items.push_back(item);
        m_cv.notify_one();
        return true;
    }

    bool pop(T &out)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_cv.wait(lock, [this] { return m_closed || !m_items.empty(); });
        if (m_items.empty()) {
            return false; // 已关闭且已取空
        }
        out = m_items.front();
        m_items.pop_front();
        return true;
    }

    bool tryPop(T &out)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_items.empty()) return false;
        out = m_items.front();
        m_items.pop_front();
        return true;
    }

    void close()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_closed = true;
        m_cv.notify_all();
    }

    size_t size() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_items.size();
    }

    size_t capacity() const { return m_capacity; }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<T> m_items;
    size_t m_capacity;
    bool m_closed = false;
};

} // namespace designcore

#endif // DESIGNCORE_PROGRESS_H