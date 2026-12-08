// 媒体 / 缩略图 / 缓存预算这一组的入口（实现在 ProbeMedia.cpp）。
#pragma once

namespace jiwei
{
namespace probes
{

struct RunContext;

/// 媒体组：未命中返回 -1（调用方继续下一组）；命中返回探针的退出码。
int runMediaProbes(RunContext &ctx);

} // namespace probes
} // namespace jiwei
