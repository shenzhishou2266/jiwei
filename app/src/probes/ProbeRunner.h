// CLI 探针调度：--show / --grab-page / --debug-* 的全部实现。
// 从 main.cpp 迁出（原先约 1050 行住在 main() 里）：启动流程与调试装置分离，
// main.cpp 只剩应用启动；探针自带定时器编排与自退出，互不依赖启动细节。
//
// 用法（main.cpp）：窗口构造并 show() 之后调用；命中探针时本函数执行完探针
// 并返回其退出码，未命中返回 -1（调用方进入正常事件循环）。
#pragma once

namespace jiwei
{

struct AppContext;
class MainWindow;

namespace probes
{

/// 已有探针命中并执行完毕时返回其退出码；没有命中返回 -1。
int runProbes(MainWindow &window, const AppContext *context);

} // namespace probes
} // namespace jiwei
