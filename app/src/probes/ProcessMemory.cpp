// 探针用的进程内存快照（见头文件）。只服务 `--debug-*`。
//
// windows.h 必须在 Qt 头之前：本文件不包含 Qt 头（只经 `ProcessMemory.h` 拿 QString），
// 与 `TimelineWindow.cpp` 顶部那条注释同一条理由（否则 winnt.h 会报 "No Target Architecture"）。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <psapi.h>

#include "probes/ProcessMemory.h"

namespace jiwei
{
namespace probes
{

ProcessMemorySnapshot processMemorySnapshot()
{
    ProcessMemorySnapshot snapshot;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX counters{};
    // `K32GetProcessMemoryInfo` 由 kernel32 导出（Win7+），不必额外链 psapi.lib；
    // `GetProcessMemoryInfo` 那个别名才要 psapi.lib。
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters),
                                sizeof(counters))) {
        snapshot.workingSetBytes = quint64(counters.WorkingSetSize);
        snapshot.privateBytes = quint64(counters.PrivateUsage);
        snapshot.peakWorkingSetBytes = quint64(counters.PeakWorkingSetSize);
        snapshot.pagefileBytes = quint64(counters.PagefileUsage);
    }
#endif
    return snapshot;
}

QStringList processMemoryFields(const ProcessMemorySnapshot &snapshot)
{
    const auto mb = [](quint64 bytes) {
        return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1);
    };
    return {QStringLiteral("wsMB=%1").arg(mb(snapshot.workingSetBytes)),
            QStringLiteral("privateMB=%1").arg(mb(snapshot.privateBytes)),
            QStringLiteral("peakMB=%1").arg(mb(snapshot.peakWorkingSetBytes)),
            QStringLiteral("pagefileMB=%1").arg(mb(snapshot.pagefileBytes))};
}

QString processMemoryLine(const QString &tag)
{
    QStringList fields;
    fields << tag;
    fields += processMemoryFields(processMemorySnapshot());
    return fields.join(QLatin1Char(' '));
}

} // namespace probes
} // namespace jiwei
