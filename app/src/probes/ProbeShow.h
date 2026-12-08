// 窗口与截图组（`--show ...` 以及它带出的 `--grab-page` / `--debug-dump-*`）。
//
// 这一组原来占 `ProbeRunner::runProbes` 的 1,700 多行：每个 `--show X` 分支各开一扇窗，
// 再把该窗的调试/抓图参数接在同一个事件循环里。开了窗之后流程还要落到后面的探针
// （`--debug-goals-tab` 等），所以入口返回 **-1 = 继续**，而不是把“开过窗”当成退出。
// 每个窗口一个 .cpp（`ProbeShowDetail.cpp` 等），共用 `ProbeShowWindows.h` 的 ShowState。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 按 `--show` 打开对应的窗并挂好抓图/导出/退出定时器；没命中就什么都不做。
/// 返回 -1 表示"没处理/处理完但流程继续"，>=0 表示已经进入事件循环并带回退出码。
int runShowProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
