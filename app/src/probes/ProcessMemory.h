// 探针用的**进程内存快照**（`--debug-timeline-mem` 与它同一族）。
//
// 为什么要有这一层：任务管理器那一列是 Working Set，而"关掉窗口之后对象到底有没有释放"
// 要看 Private Usage；两者在 Windows 上不是一回事（堆释放后 WS 往往不立刻归还）。探针
// 必须把两个都写出来，否则"关掉没降"会被读成"泄漏"。
//
// 只服务探针（`--debug-*`），不进任何产品路径。Windows 之外的构建给零值——本仓只支持
// MSVC/Windows（见 `CMakeLists.txt` 开头），但让测试目标与静态分析不至于因为平台宏而编不过。
#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace jiwei
{
namespace probes
{

struct ProcessMemorySnapshot
{
    quint64 workingSetBytes = 0;
    quint64 privateBytes = 0;
    quint64 peakWorkingSetBytes = 0;
    quint64 pagefileBytes = 0;
};

/// 当前进程的内存计数（`K32GetProcessMemoryInfo`；失败时全零）。
ProcessMemorySnapshot processMemorySnapshot();

/// 报告里的那几格（`wsMB` / `privateMB` / `peakMB` / `pagefileMB`），不含 tag。
QStringList processMemoryFields(const ProcessMemorySnapshot &snapshot);

/// 只带进程内存的一行（窗口已经销毁之后用它——那时没有窗口内的缓存/池子可读）。
QString processMemoryLine(const QString &tag);

} // namespace probes
} // namespace jiwei
