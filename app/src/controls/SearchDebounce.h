// 搜索框的单次去抖（架构审查候选 3，ADR-0066）：与 `TimelineWindow::m_searchTimer` 同一口径。
//
// 只要"按键 → 整份读 + 查询 + 重排"这条路径存在，连续输入就会把同一个查询做 N 遍。
// 这层只回答"什么时候该刷一次"，不碰查询本身：
//   - `setText(trimmed)`：每次输入都重启 200ms 单次表（trailing debounce）；
//   - trim 后与**上次已应用**的搜索词相同 → 不启动，并停掉挂起的表；
//   - `cancelPending(trimmed)`：给所有"立即刷新"路径用（tab/排序/数据变化/写入后）。
//     停表并把当前词记为已应用——这次刷新本来就会用这个词，到点再刷只会是同一份结果。
//
// 刻意不持目标快照、不做页内过滤（ADR-0001 / ADR-0054 / ADR-0066）：搜索语义住在
// Rust 查询里（大小写、父子链展开、状态 tab 的独立卡片），页内另写一套必然漂移。
// 去抖把"每键一次"收成"停手后一次"，省掉的是重复动作，不是把数据留在内存里。
#pragma once

#include <QString>
#include <QTimer>

#include <functional>
#include <utility>

namespace jiwei
{

class SearchDebounce
{
public:
    using RefreshHandler = std::function<void()>;

    /// 与时间线搜索框一致：200ms、单次。
    static constexpr int kDefaultIntervalMs = 200;

    explicit SearchDebounce(RefreshHandler onRefresh = {}, int intervalMs = kDefaultIntervalMs)
        : m_onRefresh(std::move(onRefresh))
    {
        m_timer.setSingleShot(true);
        m_timer.setInterval(intervalMs);
        // 以定时器本身作 context：本对象析构时连接随定时器一起消失。
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this]() { fire(); });
    }

    /// 输入变化（调用方已 trim）。与上次已应用文本相同则只停表，不刷新。
    void setText(const QString &trimmed)
    {
        if (trimmed == m_applied) {
            cancel();
            return;
        }
        m_pending = trimmed;
        m_hasPending = true;
        m_timer.start(); // 单次表：每次按键都重新计时
    }

    /// 立即刷新前调用：停掉挂起的搜索刷新，并把当前搜索词记为已应用。
    void cancelPending(const QString &trimmed)
    {
        cancel();
        m_applied = trimmed;
    }

    bool isPending() const { return m_hasPending; }
    QString pendingText() const { return m_pending; }

private:
    void cancel()
    {
        m_timer.stop();
        m_hasPending = false;
        m_pending.clear();
    }

    void fire()
    {
        if (!m_hasPending) {
            return;
        }
        const QString text = m_pending;
        cancel();
        if (text == m_applied) {
            return;
        }
        m_applied = text; // 先记账再回调：回调里的 refresh() 会再 cancelPending 一次
        if (m_onRefresh) {
            m_onRefresh();
        }
    }

    QTimer m_timer;
    RefreshHandler m_onRefresh;
    QString m_applied;
    QString m_pending;
    bool m_hasPending = false;
};

} // namespace jiwei
