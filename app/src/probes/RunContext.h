// 探针组之间共享的**运行上下文**：主窗口、应用上下文、原始 argv 与一次解析的参数表。
//
// 之前每个「组」都按位置参数传四样东西（`window, context, args, probeArgs`），签名越写越长；
// 窗口与截图组还要在组内共享“已经打开了哪扇窗”的短暂状态。收成一个引用聚合之后：
//   - 组函数只收一个 `RunContext&`；
//   - 新增组时不必再改所有签名；
//   - “打开过的窗”这类状态可以随上下文走，而不是散在 3,000 行的分发函数里。
//
// 它只持有**引用/指针**：argv 与 ProbeArgs 属于 `runProbes` 的栈帧，组函数不得把它存起来
// 活过这次调用（探针进程做完就退，没有异步跨栈的寿命需求）。
#pragma once

#include <QStringList>

namespace jiwei
{

class MainWindow;
struct AppContext;

namespace probes
{

class ProbeArgs;

struct RunContext
{
    MainWindow &window;
    const AppContext *context;
    const QStringList &args;
    const ProbeArgs &probeArgs;
};

} // namespace probes
} // namespace jiwei
