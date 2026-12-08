// 对话框与主题组（`--debug-dialog` / `--debug-flash-startup` / `--tray-menu-shot` / `--switch-theme`）。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 未命中返回 -1；命中返回探针退出码。
int runUiProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
