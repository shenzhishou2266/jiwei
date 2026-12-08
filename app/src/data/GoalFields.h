// 目标详情窗的字段位：与 Rust 核心 `goals_ops::fields` / FFI
// `jiwei_goals_update_fields_masked` 的 mask 一一对应（ADR-0164）。
//
// 详情窗只把**用户真正改过**的字段交给核心；这里定义位序，C++ 侧的脏标记、
// 写请求与 repository 的 masked 入口都读它。加字段往下加，别改已有位的含义
// （两边是同一个 ABI 约定）。
#pragma once

#include <QtGlobal>

namespace jiwei
{

enum class GoalField : unsigned char
{
    Title = 0,
    Description,
    ProcessAnalysis,
    ResultFeedback,
    GoalType,

    Count
};

/// 字段 → mask 位（bit0 标题 / bit1 描述 / bit2 过程分析 / bit3 结果反馈 / bit4 类型）。
inline constexpr quint32 goalFieldBit(GoalField field)
{
    return 1u << static_cast<quint32>(field);
}

/// 五个字段全置位（整组更新入口用，与核心的 `fields::ALL` 同值）。
inline constexpr quint32 kAllGoalFields =
    (1u << static_cast<quint32>(GoalField::Count)) - 1u;

} // namespace jiwei
