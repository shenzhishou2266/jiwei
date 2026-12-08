#include "probes/ProbeShow.h"
#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

#include <QCoreApplication>

namespace jiwei
{
namespace probes
{

int runShowProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;

    const int showArg = int(probeArgs.indexOf(QStringLiteral("--show")));
    if (showArg < 0 || showArg + 1 >= args.size()) {
        return -1;
    }

    const QString target = args.at(showArg + 1);
    ShowState state;
    int result = -1;
    if (target == QStringLiteral("detail")) {
        result = runShowDetail(ctx, showArg, state);
    } else if (target == QStringLiteral("addgoal")) {
        result = runShowAddGoal(ctx, showArg, state);
    } else if (target == QStringLiteral("timeline")) {
        result = runShowTimeline(ctx, showArg, state);
    } else if (target == QStringLiteral("board")) {
        result = runShowBoard(ctx, showArg, state);
    } else if (target == QStringLiteral("quick")) {
        result = runShowQuick(ctx, showArg, state);
    } else if (target == QStringLiteral("video")) {
        result = runShowVideo(ctx, showArg, state);
    } else if (target == QStringLiteral("report")) {
        result = runShowReport(ctx, showArg, state);
    } else if (target == QStringLiteral("viewer")) {
        result = runShowViewer(ctx, showArg, state);
    } else if (target == QStringLiteral("widget")) {
        result = runShowWidget(ctx, showArg, state);
    }
    if (result >= 0) {
        return result;
    }

    QWidget *shown = state.shown;
        if (shown != nullptr) {
            shown->setAttribute(Qt::WA_DeleteOnClose);
            shown->show();
            shown->raise();
            shown->activateWindow();
            // --grab-page 与 --show 组合：延时截取该顶层窗（报表窗等非 MainWindow
            // 子窗口，findChild 找不到，需在此处抓取）
            const int grabArg2 = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
            if (grabArg2 >= 0 && grabArg2 + 1 < args.size()) {
                const QString file2 = args.at(grabArg2 + 1);
                QWidget *shownPtr = shown;
                // --grab-delay <ms>：延后抓图与退出。展开下拉菜单（--quick-combo）时
                // MenuPanel::exec() 的嵌套事件循环会挡住本定时器，需要从外部抓屏。
                // 因此这条路径要把进程多留一会儿。
                int grabDelay = 2500;
                const int delayArg = int(probeArgs.indexOf(QStringLiteral("--grab-delay")));
                if (delayArg >= 0 && delayArg + 1 < args.size()) {
                    grabDelay = args.at(delayArg + 1).toInt();
                    if (grabDelay <= 0) {
                        grabDelay = 2500;
                    }
                }
                QTimer::singleShot(grabDelay, [shownPtr, file2]() {
                    shownPtr->grab().save(file2);
                    // 探针退出用 `exit(0)` 而不是 `quit()`：`--show report --grab-page`
                    // 曾出现 quit() 后主事件循环不返回（间歇性），exit(0) 退所有循环。
                    QCoreApplication::exit(0);
                });
            }
        }

    return -1;
}

} // namespace probes
} // namespace jiwei
