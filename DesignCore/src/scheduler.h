#ifndef DESIGNCORE_SCHEDULER_H
#define DESIGNCORE_SCHEDULER_H

#include <QVector>

namespace designcore {

/*
 * 客户端多任务公平调度（对应设计文档 10 / 13.3）：
 * 多个上传任务共享数据通道时，按 DRR（Deficit Round Robin）思想轮转分配发送机会：
 *   - 没有 credit、没有数据或不在上传状态的任务标记为 not eligible，直接跳过；
 *   - 每次选中任务后，调用方用 consume() 扣掉本次实际发送的字节；
 *   - 大块任务扣成负 deficit，需要经过若干轮才能重新被选中，从而不会饿死小块任务。
 */
class DrrScheduler
{
public:
    void addTask(int id, qint64 quantumBytes);
    void removeTask(int id);
    void setActive(int id, bool active);
    void setEligible(int id, bool eligible);

    // 返回下一个可发送的任务 id；没有任何可发送任务时返回 -1。
    int next();

    // 选中任务后，记录本次实际发送的字节数（从 deficit 中扣除）。
    void consume(int id, qint64 bytes);

    qint64 deficitOf(int id) const;
    int taskCount() const { return m_entries.size(); }

private:
    struct Entry
    {
        int id = -1;
        qint64 quantum = 0;
        qint64 deficit = 0;
        bool active = true;
        bool eligible = true;
    };

    Entry *find(int id);
    const Entry *find(int id) const;

    QVector<Entry> m_entries;
    int m_cursor = 0;
};

} // namespace designcore

#endif // DESIGNCORE_SCHEDULER_H