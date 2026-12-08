// 设置页与应用生命周期的探针组（ADR-0142–0146）。
//
// 一行一个 flag 的知识仍以 `ProbeCatalog.cpp` 为准；本文件只做分发。
#pragma once

namespace jiwei::probes
{
struct RunContext;
int runLifecycleProbes(RunContext &ctx);
} // namespace jiwei::probes
