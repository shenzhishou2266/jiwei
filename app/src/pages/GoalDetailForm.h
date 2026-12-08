// 目标详情窗的**编辑会话**：记住打开时那一份字段值，保存时只交回真正改过的字段。
//
// 为什么需要它（ADR-0164）：详情窗此前把五个字段整组交给核心，而每扇窗持有的都是
// **打开时**的快照。两个窗口先后保存时，后保存的会把先保存的字段打回旧值。现在
//   - 基线 = 打开时那一份；`dirtyMask(current)` 逐字段比较当前值；
//   - 只有置位字段进入写请求（未置位字段由核心保留磁盘上的最新值）；
//   - 写失败时窗口不关、草稿不动，下一次重试仍是同一份脏标记。
//
// 这一层是**纯值对象**：不碰控件、不碰 FFI，所以"哪几格算改过"可以脱离对话框单测。
#pragma once

#include <QString>

#include "data/GoalFields.h"

namespace jiwei
{

/// 详情窗的五个可编辑值（四个文本字段 + 类型）。允许空标题（行为）。
struct GoalDetailValues
{
    QString title;
    QString description;
    QString processAnalysis;
    QString resultFeedback;
    int goalType = 0;

    bool operator==(const GoalDetailValues &) const = default;
};

class GoalDetailForm
{
public:
    GoalDetailForm() = default;
    explicit GoalDetailForm(const GoalDetailValues &saved) : m_saved(saved) {}

    /// 换成"已保存"的那一份（首次装载 / 保存成功后）。
    void reset(const GoalDetailValues &saved) { m_saved = saved; }
    const GoalDetailValues &savedValues() const { return m_saved; }

    /// 当前值与基线逐字段比较，返回置位掩码（0 = 没有改动，不写盘）。
    quint32 dirtyMask(const GoalDetailValues &current) const;
    bool anyDirty(const GoalDetailValues &current) const { return dirtyMask(current) != 0; }

    /// 保存成功后让基线跟上（详情窗成功即关闭，这里仍保持对象语义完整）。
    void markSaved(const GoalDetailValues &current) { m_saved = current; }

private:
    GoalDetailValues m_saved;
};

} // namespace jiwei
