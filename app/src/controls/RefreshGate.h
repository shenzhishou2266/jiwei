// 隐藏页的刷新闸门（架构审查候选 2，ADR-0065）：把"可见就刷、不可见只记脏、
// 显示时补一次"收成一份口径，统计页与目标页共用。
//
// 为什么不是 QObject / 全局单例：它只回答三个问题（现在刷不刷、显示时补不补、刷完
// 清不清），没有信号也没有生命周期。可见性由调用方用 `isVisible()` 传进来，所以它
// 不依赖 QWidget，可以直接单测。
//
// 时序（与 TimelineWindow / ReportWindow 各自手写的那两段是同一口径）：
//   - 数据变化：`onDataChanged(visible)` —— 可见返回 true（调用方立即刷新）；
//     不可见只置脏、返回 false（不查询、不建卡）。
//   - 显示：`shouldRefreshOnShow()` —— 脏（含首次显示）返回 true 并清脏；
//     干净返回 false（不重复刷新）。
//   - 刷新成功：`markClean()`；刷新失败、想下次再试：`markDirty()`。
#pragma once

namespace jiwei
{

class RefreshGate
{
public:
    /// 默认是脏的：页面构造时不预载，首次 `show` 必须取一次数。
    RefreshGate() = default;

    /// 明确指定初始状态（测试，以及"空页面不需要首刷"的调用方用）。
    explicit RefreshGate(bool dirty)
        : m_dirty(dirty)
    {
    }

    /// 数据变了。可见 → 立即刷新（保持干净）；不可见 → 只记脏。
    bool onDataChanged(bool visible)
    {
        if (!visible) {
            m_dirty = true;
            return false;
        }
        m_dirty = false;
        return true;
    }

    /// 显示事件问一次：脏（含首次）→ 这次补刷并清脏；干净 → 不重复刷。
    bool shouldRefreshOnShow()
    {
        if (!m_dirty) {
            return false;
        }
        m_dirty = false;
        return true;
    }

    /// 刷新真的完成了（显式刷新路径也调它，避免下一次 show 白刷一遍）。
    void markClean() { m_dirty = false; }

    /// 刷新没完成（例如核心这次没给出快照）：留着脏，下一次显示或变化再试。
    void markDirty() { m_dirty = true; }

    bool isDirty() const { return m_dirty; }

private:
    bool m_dirty = true;
};

} // namespace jiwei
