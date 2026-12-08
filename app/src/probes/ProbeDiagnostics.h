// 启动 / 计时 / 听写 / 设置这一组诊断探针的入口（实现在 ProbeDiagnostics.cpp）。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 启动 / 计时 / 听写 / 设置组：未命中返回 -1；命中返回探针的退出码。
int runDiagnosticsProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
