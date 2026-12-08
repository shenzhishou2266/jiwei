// 闹钟探针（票 08–10）：只读快照、写事务 / 上限 / 坏文件 / 写失败、假时钟判定、
// 补响、响铃状态机、数据目录切换、几何与截图。
//
// 从 `ProbeDiagnostics.cpp` 搬出来（与 `TimelineProbes` / `BoardProbes` 同一个接缝）：
// 探针流程不为它们新开生产接口，实参仍是 `RunContext`；报告字段与取样点逐字不变。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 跑闹钟这一组；命中返回探针退出码（0），未命中返回 -1。
int runAlarmProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
