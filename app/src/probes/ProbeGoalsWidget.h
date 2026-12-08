// 目标页 / 小组件 / 页面计时这一组（`--debug-goals-tab`、single-window、widget 同步、
// `--debug-page-timing`，以及 `--page` / `--grab-page` / `--debug-dump-deltas` 的收尾）。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 未命中返回 -1；命中返回探针退出码。
int runGoalsWidgetProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
