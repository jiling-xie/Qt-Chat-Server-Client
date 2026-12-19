#include "scheduler.h"

namespace designcore {

void DrrScheduler::addTask(int id, qint64 quantumBytes)
{
    if (find(id) != nullptr) return;
    Entry e;
    e.id = id;
    e.quantum = quantumBytes > 0 ? quantumBytes : 1;
    e.deficit = 0;
    e.active = true;
    e.eligible = true;
    m_entries.append(e);
}

void DrrScheduler::removeTask(int id)
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).id == id) {
            m_entries.remove(i);
            if (m_cursor >= m_entries.size()) {
                m_cursor = 0;
            }
            return;
        }
    }
}

DrrScheduler::Entry *DrrScheduler::find(int id)
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries[i].id == id) return &m_entries[i];
    }
    return nullptr;
}

const DrrScheduler::Entry *DrrScheduler::find(int id) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).id == id) return &m_entries.at(i);
    }
    return nullptr;
}

void DrrScheduler::setActive(int id, bool active)
{
    Entry *e = find(id);
    if (e) e->active = active;
}

void DrrScheduler::setEligible(int id, bool eligible)
{
    Entry *e = find(id);
    if (e) e->eligible = eligible;
}

int DrrScheduler::next()
{
    const int n = m_entries.size();
    if (n == 0) return -1;

    for (int round = 0; round < 64; ++round) {
        bool anyEligible = false;
        for (int i = 0; i < n; ++i) {
            const int idx = (m_cursor + i) % n;
            Entry &e = m_entries[idx];
            if (!e.active || !e.eligible) {
                continue; // 没有 credit / 没有数据 / 非上传态：跳过
            }
            anyEligible = true;
            e.deficit += e.quantum;
            if (e.deficit > 0) {
                m_cursor = (idx + 1) % n;
                return e.id;
            }
        }
        if (!anyEligible) {
            return -1; // 所有任务都不可发送
        }
    }
    return -1;
}

void DrrScheduler::consume(int id, qint64 bytes)
{
    Entry *e = find(id);
    if (e && bytes > 0) {
        e->deficit -= bytes;
    }
}

qint64 DrrScheduler::deficitOf(int id) const
{
    const Entry *e = find(id);
    return e ? e->deficit : 0;
}

} // namespace designcore