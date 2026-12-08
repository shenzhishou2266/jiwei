// 报表窗 / 设置页 / 统计页这一轮的只读测量面。
//
// 报表窗：用合成目标行直接铺满条目池，量「搜索一次 / 换排序一次 / 重画一帧」；
// 设置页：把页面留在后台，量更新检查状态与听写下载器信号打进来时真的刷了几次；
// 统计页：合成热力图 / 周柱图的悬停，量同格内 mouseMove 是否还在重拼 tooltip 文案。
//
// 这里只做测量，不改变生产语义；探针调用前后生产代码走的仍是同一批函数。
#pragma once

#include "probes/RunContext.h"

#include <QString>

namespace jiwei
{
class ReportWindow;

namespace probes
{

class PagePerfProbe
{
public:
    // ---- 报表窗（friend；见 ReportWindow.h）----
    static void fillReportRows(ReportWindow &window, int count);
    static void setReportSearch(ReportWindow &window, const QString &text);
    static void setReportSort(ReportWindow &window, int sortIndex);
    static void rebuildReport(ReportWindow &window);
    static int reportPoolSize(const ReportWindow &window);
    static int reportShownCards(const ReportWindow &window);
};

/// `--debug-report-perf <报告>`：合成 313 / 2000 行，量搜索、排序、重画；
/// 报表取数另报 `reportLoadUs` / `reportGoalsMisses`（第二次应命中 goals 读快照）。
int runReportPerfProbe(RunContext &ctx, const QString &report);

/// `--debug-settings-refresh <报告> [次数]`：设置页留在后台时，更新状态 / 下载器信号
/// 打进来各花多少时间；随后真的切过去，确认显示的是最新状态。
int runSettingsRefreshProbe(RunContext &ctx, const QString &report, int iterations);

/// `--debug-stats-hover <报告>`：统计页热力图 / 周柱图的合成悬停。
/// 同一格 100 次 mouseMove 应只构建 1 次 tooltip 文案；跨 5 格构建 5 次。
int runStatsHoverProbe(RunContext &ctx, const QString &report);

} // namespace probes
} // namespace jiwei
