#include "probes/ProbeRunner.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "probes/ProbeArgs.h"       // 一次解析 argv：flag → 位置（替代 153 处线性扫描）
#include "probes/ProbeDiagnostics.h" // 启动/计时/听写/设置组
#include "probes/ProbeLifecycle.h"   // 设置页与应用生命周期（更新 / 关闭 / 自启 / 单实例）
#include "probes/ProbeMedia.h"      // 媒体组：一行一个 flag 的表（从 runProbes 分出来的第一块）
#include "probes/ProbeScreen.h"     // 重复文件名 / 上屏连拍（窗口组与剩余诊断共用）
#include "probes/ProbeShow.h"       // 窗口与截图组（--show / --grab-page / --debug-dump-*）
#include "probes/ProbeUi.h"          // 对话框与主题组
#include "probes/ProbeBoardDebug.h"  // 分析板调试组
#include "probes/ProbeGoalsWidget.h" // 目标页 / 小组件 / 页面计时组
#include "probes/RunContext.h"      // 组之间共享的 window/context/args/probeArgs
#include "probes/ProbeCatalog.h" // --probe-list 的目录（测试盯着它与代码一致）
#include "probes/ProbeReport.h"     // 探针报告的共用写法（writeProbeReport）
#include "probes/ProcessMemory.h"   // --debug-timeline-mem：进程内存（WS / private）
#include "probes/TimelineProbes.h" // 时间线窗的探针面（friend；见 ADR-0038）

#include <QApplication>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QImageReader>
#include <QMenu>
#include <QPointer>
#include <QFont>
#include <QIcon>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include "MainWindow.h"
#include "appcontext.h"
#include "audio/AudioService.h" // --probe-sound-slots：预设名 → 实际文件路径
#include "data/Settings.h"
#include "data/SettingsText.h"
#include "data/SoundSources.h"
#include "dictation/Service.h" // --debug-dictation-mem：模型装。卸载的进程内。
#include "durationtext.h" // --probe-video-thumb：时长文案与卡片角标同一个口。
#include "pages/GoalCard.h"
#include "pages/GoalsPage.h"
#include "pages/HomePage.h" // --debug-widget-goal-sync：按页取目标名标。
#include "pages/goals_dialogs.h"
#include "pages/PomodoroPage.h"
#include "pages/SettingsPage.h"
#include "pages/StatsPage.h"
#include "pages/TimerPage.h"
#include "controls/TextInputDialog.h"
#include "theme/Theme.h"
#include "windows/QuickTimelineInputWindow.h"
#include "windows/TimelineWindow.h" // --debug-timeline-single-window：同一个目标只留一个窗。
#include "data/BoardStore.h"
#include "windows/BoardTemplates.h"
#include "windows/BoardWindow.h" // --show board：分析板（Phase 2 截图核对）
#include "windows/ImageViewerWindow.h"
#include "windows/MediaCaches.h"    // --debug-media-cache-budget：总账（ADR-0087）
#include "windows/MediaFactsMemo.h" // 探针进程才挂按路径的读次数/字节数（ADR-0087）
#include "windows/VideoPlayerWindow.h" // --show video：视频播放窗（票 05）
#include "windows/AttachmentStore.h" // --debug-board-media：附件相对/绝对路径的口径
#include "windows/ShellThumbnailProvider.h" // --probe-shell-thumb：生产缩略图源（进程外 Shell）
#include "windows/video_thumbs.h" // --probe-video-thumb：遗留的进程内抽帧（对照/单测）
#include "windows/WidgetWindow.h"
#include "tray/TrayIcon.h"
#include "windows/ReportWindow.h"
#include "windows/TimelineWindow.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPixmap>
#include <QThread>

#include <algorithm>

namespace
{

/// 调试探针的公共落盘：把逐行结论写进文本文件（UTF-8 + 末尾换行）。
void writeLines(const QString &path, const QStringList &lines)
{
    QFile out(path);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
}

} // namespace

namespace jiwei
{
namespace probes
{

int runProbes(MainWindow &window, const AppContext *context)
{
    // --probe-list：打印探针目录并退出。
    //
    // 存在的理由：这里有 140 多个 flag，而**没有任何地方给出完整清单**。目录在
    // `probes/ProbeCatalog.{h,cpp}`；分发已按组拆到 `ProbeDiagnostics/Media/Ui/BoardDebug/
    // Show/GoalsWidget` 这些文件里，本文件只保留 `--probe-list` 与按组调度。
    // `ProbeCatalogTest` 会盯着"代码里的 flag 都在目录里、目录里的 flag 都真的存在"。
    if (QApplication::arguments().contains(QStringLiteral("--probe-list"))) {
        for (const QString &line : formatProbeCatalog()) {
            fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        fflush(stdout);
        return 0; // 调用方据此直接退出（不建窗口）
    }

    // 一次解析 argv，之后各组分头处理；本文件只做调度，不再持有任何 flag 知识。
    const QStringList args = QApplication::arguments();
    const ProbeArgs probeArgs(args);
    RunContext ctx{window, context, args, probeArgs};

    // **探针进程才挂**"每个路径读了几次 / 多少字节"这两张表（ADR-0087）：普通进程不为每。
    // 文件常驻一条记录；`reads()` / `bytesRead()` 两个总数任何进程都精确。认的是探针/截图
    // 这一类命令行（`--debug-*`、`--probe-*`、`--show`、`--grab-page`），不是"整个应用常开"。
    for (const QString &arg : args) {
        // 前缀用 `mid(2)` 比：带引号的 `--debug-` 这种字面量会被 `ProbeCatalogTest`
        // 当成一个 flag（它扫的是源码字节，注释也扫）。
        const QString head = arg.startsWith(QLatin1String("--")) ? arg.mid(2) : QString();
        if (head.startsWith(QLatin1String("debug-")) || head.startsWith(QLatin1String("probe-"))
            || arg == QLatin1String("--show") || arg == QLatin1String("--grab-page")) {
            media_facts::setProbeAccounting(true);
            break;
        }
    }

    // 设置页与应用生命周期这一组：更新 / 关闭 / 自启 / 单实例（ProbeLifecycle.cpp）。
    if (const int lifecycleResult = runLifecycleProbes(ctx); lifecycleResult >= 0) {
        return lifecycleResult;
    }

    // 启动 / 计时 / 听写 / 设置这一组：实现在 probes/ProbeDiagnostics.cpp。
    if (const int diagnosticsResult = runDiagnosticsProbes(ctx); diagnosticsResult >= 0) {
        return diagnosticsResult;
    }

    // 媒体 / 缩略图 / 缓存预算这一组：一行一个 flag 的表在 probes/ProbeMedia.cpp。
    if (const int mediaResult = runMediaProbes(ctx); mediaResult >= 0) {
        return mediaResult;
    }

    // 对话框与主题组：--debug-dialog / flash / tray / switch-theme（ProbeUi.cpp）。
    if (const int uiResult = runUiProbes(ctx); uiResult >= 0) {
        return uiResult;
    }

    // 分析板调试组：--debug-analysis-board / board-media / board-reopen（ProbeBoardDebug.cpp）。
    if (const int boardResult = runBoardDebugProbes(ctx); boardResult >= 0) {
        return boardResult;
    }

    // 窗口与截图组：--show / --grab-page / --debug-dump-*（ProbeShow.cpp）。
    // 返回 -1 = 没开窗或开窗后继续跑后面的探针；>=0 = 事件循环已经结束，直接交回退出码。
    if (const int showResult = runShowProbes(ctx); showResult >= 0) {
        return showResult;
    }

    // 目标与小组件组：goals-tab / single-window / widget 同步 / page-timing（ProbeGoalsWidget.cpp）。
    if (const int goalsResult = runGoalsWidgetProbes(ctx); goalsResult >= 0) {
        return goalsResult;
    }

    return -1;
}

} // namespace probes
} // namespace jiwei

