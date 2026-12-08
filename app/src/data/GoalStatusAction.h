// 目标状态变更的**动作号**——GUI、数据层、音频、FFI 与 Rust 核心共用的那一套词汇。
//
// 这些整数**就是 ABI 契约**（`jiwei_goals_change_status(handle, id, action)`），也是 Rust
// `jiwei_core::goals_ops::StatusAction` 的次序。此前它只以裸 int + 注释的形式散在五处
//（`GoalCard` 的排列数组、`GoalCard.h` 的信号注释、`SettingsText` 的 switch、`jiwei_ffi.h`
// 的注释、Rust 的 match），而"哪一处说错了"没有任何测试能发现（架构复盘候选 6）。
//
// 现在 C++ 侧有名字了：**类型跟着数据一路走**，`static_cast<int>` 只出现在 FFI 边界那一处。
// 两侧各有一条测试钉住同一份契约：`GoalStatusSlotsTest`（C++，这四个值）与
// `jiwei-ffi-c` 的 `status_action_ffi_values_are_the_contract`（Rust，0..3 → 四个动作）。
#pragma once

namespace jiwei
{

/// 用户要求目标变成什么。**值不可改**：它是磁盘/FFI 契约（改了就等于把"完成"读成"搁置"）。
enum class GoalStatusAction
{
    Complete = 0,   ///< 完成（重复目标另有"完成一次"，走 `incrementRecurring`）
    Fail = 1,       ///< 失败
    Pending = 2,    ///< 搁置
    Reactivate = 3, ///< 重新开始
};

} // namespace jiwei
