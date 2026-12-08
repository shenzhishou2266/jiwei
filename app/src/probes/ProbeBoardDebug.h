// 分析板调试组（`--debug-analysis-board` / `--debug-board-media` / `--debug-board-reopen`）。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 未命中返回 -1；命中返回探针退出码。
int runBoardDebugProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
