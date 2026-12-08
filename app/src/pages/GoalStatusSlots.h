// 目标卡片那排状态按钮的**槽位**，以及"哪个槽位发出哪个动作"这条唯一的映射。
//
// 为什么单开一个 module（架构复盘候选 6）：槽位序是**视觉序**（
// 布局固定顺序：完成一次 / 完成 / 失败 / 开始 / 搁置），而动作号是**磁盘序**
//（完成 / 失败 / 搁置 / 重新开始）。两者是个排列——`SlotStart` 发的是"重新开始"（3）、
// `SlotPending` 发的是"搁置"（2）。这个排列此前是一个私有数组 `{-1, 0, 1, 3, 2}` + 一句注释，
// 而且**没有任何测试发过那个信号**：谁重排一下槽位，长按"开始"就会把目标改成"搁置"。
//
// 现在排列是一个具名纯函数（可测），`-1` 哨兵没了（`Once` 不是状态动作，返回 false）。
#pragma once

#include "data/GoalStatusAction.h"

namespace jiwei
{

/// 状态按钮的槽位（**视觉序**，不是动作号）。别与「提示音槽位」混：那个说的是"什么时候响"。
enum class GoalStatusSlot
{
    Once,     ///< "完成一次"（仅重复目标；走 `incrementRecurring`，**不是**状态变更）
    Complete, ///< 完成
    Fail,     ///< 失败
    Start,    ///< 开始（对应动作 `Reactivate`）
    Pending,  ///< 搁置
    Count,    ///< 槽位数（不是槽位）
};

/// 槽位数——给"按槽位序遍历/建数组"用（`int(GoalStatusSlot::Count)` 读起来太吵）。
inline constexpr int kGoalStatusSlotCount = int(GoalStatusSlot::Count);

/// 这个槽位被长按时发出哪个动作；`Once` 走的是另一件事（完成一次），返回 false。
///
/// 形状与 `soundSlotForStatusAction()` 一致（`bool f(x, T &out)`）：调用方据 false 决定"这不是
/// 状态动作"，而不是去猜一个动作号。
bool statusActionForSlot(GoalStatusSlot slot, GoalStatusAction &out);

} // namespace jiwei
