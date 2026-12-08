#include "probes/ProbeGoalsWidget.h"
#include "probes/RunContext.h"


#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "probes/ProbeArgs.h"       // 一次解析 argv：flag → 位置（替代 153 处线性扫描）
#include "probes/ProbeDiagnostics.h" // 启动/计时/听写/设置组
#include "probes/ProbeMedia.h"      // 媒体组：一行一个 flag 的表（从 runProbes 分出来的第一块）
#include "probes/ProbeScreen.h"     // 重复文件名 / 上屏连拍（窗口组与剩余诊断共用）
#include "probes/ProbeShow.h"       // 窗口与截图组（--show / --grab-page / --debug-dump-*）
#include "probes/RunContext.h"      // 组之间共享的 window/context/args/probeArgs
#include "probes/ProbeCatalog.h" // --probe-list 的目录（测试盯着它与代码一致）
#include "probes/ProbeReport.h"     // 探针报告的共用写法（writeProbeReport）
#include "probes/ProcessMemory.h"   // --debug-timeline-mem：进程内存（WS / private）
#include "probes/GoalsProbes.h"    // 目标页的探针面（friend；见 ADR-0038）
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
#include "pages/AlarmPage.h"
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

namespace jiwei
{
namespace probes
{

int runGoalsWidgetProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;

    // --debug-widget-open-mode <file>：主页在闹钟模式时，从小组件打开主窗。
    // 小组件分别以番茄钟 / 计时器各跑一次：主页必须显式回到小组件的计时模式，
    // 落到 page=home；闹钟页的选中页不变；小组件自己的模式不被主页反向推动。
    const int openModeArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-open-mode")));
    if (openModeArg >= 0 && openModeArg + 1 < args.size()) {
        const QString report = args.at(openModeArg + 1);
        QTimer::singleShot(900, &window, [&window, report]() {
            QStringList lines;
            HomePage *home = window.homePage();
            WidgetWindow *widget = window.debugEnsureWidgetWindow();
            if (home == nullptr || widget == nullptr) {
                lines << QStringLiteral("error=widget-or-home-missing");
                writeProbeReport(report, lines);
                QCoreApplication::exit(0);
                return;
            }
            const auto alarmPageId = [home]() {
                const QString id = home->alarmPage() != nullptr
                                       ? home->alarmPage()->selectedPageId()
                                       : QString();
                return id.isEmpty() ? QStringLiteral("<none>") : id;
            };
            lines << QStringLiteral("alarmPageBefore=%1").arg(alarmPageId());

            for (bool pomodoro : {true, false}) {
                home->setMode(HomeMode::Alarm);
                widget->debugSetTimerMode(pomodoro);
                const QString widgetBefore = widget->debugTimerModeName();
                const QString caseName = pomodoro ? QStringLiteral("pomodoro")
                                                  : QStringLiteral("timer");
                lines << QStringLiteral("case=%1 homeModeBefore=%2 alarmPageBefore=%3")
                             .arg(caseName, homeModeName(home->mode()), alarmPageId());
                // 走小组件"双击打开主窗"的同一条信号路径（同步 emit）。
                widget->debugRequestOpenMainWindow();
                lines << QStringLiteral(
                             "case=%1 homeModeAfter=%2 page=%3 alarmPage=%4 "
                             "widgetModeBefore=%5 widgetModeAfter=%6 widgetModeStable=%7")
                             .arg(caseName, homeModeName(home->mode()),
                                  home->isVisible() ? QStringLiteral("home")
                                                    : QStringLiteral("other"),
                                  alarmPageId(), widgetBefore,
                                  widget->debugTimerModeName(),
                                  widgetBefore == widget->debugTimerModeName() ? QStringLiteral("1")
                                                                               : QStringLiteral("0"));
            }
            writeProbeReport(report, lines);
            QCoreApplication::exit(0);
        });
        return QApplication::exec();
    }

    // --debug-goals-tab <file>：依次点一遍目标页的状态 tab，记录重绘次数与几何。
    // 。--debug-timeline-filter 用同一套字段，用来对比"两个页面为什么一个闪一个不。。
    if (auto *goalsPage = window.findChild<GoalsPage *>()) {
        const int goalsTabArg = int(probeArgs.indexOf(QStringLiteral("--debug-goals-tab")));
        if (goalsTabArg >= 0 && goalsTabArg + 1 < args.size()) {
            const QString report = args.at(goalsTabArg + 1);
            // 可选第三参：最后再走一次真实写动作，报 refreshCount / watcherEchoSkips
            //（候选 06）。不带第三参时行为与改前完全一致，test-goals-pool 不受影响。
            const QString writeAction = goalsTabArg + 2 < args.size()
                                            ? args.at(goalsTabArg + 2)
                                            : QString();
            QTimer::singleShot(1200, goalsPage, [goalsPage, report, writeAction]() {
                forGoalsPage(*goalsPage).debugTabProbe(report, writeAction);
            });
            return QApplication::exec();
        }
    }


    // --debug-timeline-single-window <报告>：P1-6 的第一步判据——同一个目标点两次只留一个窗口。
    //
    // 顺带。两个窗口各带一份会话内备忘"的代价量出来：先走用户入口（GoalsPage）点两次；如。
    // 单窗口已经生效（只剩一个），再**直接**建第二个窗口当"改前/不同窗口"的对照，分别报两边
    // 的图。视频/容器头备忘。共享缓存要不要做，就看这组数。
    const int singleWindowArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-single-window")));
    if (singleWindowArg >= 0 && singleWindowArg + 1 < args.size()) {
        const QString report = args.at(singleWindowArg + 1);
        auto *goals = window.findChild<GoalsPage *>();
        auto *lines = new QStringList;
        const auto windowsNow = []() {
            QList<TimelineWindow *> result;
            for (QWidget *top : QApplication::topLevelWidgets()) {
                if (auto *candidate = qobject_cast<TimelineWindow *>(top)) {
                    result.append(candidate);
                }
            }
            return result;
        };
        const auto snapshot = [lines, windowsNow](const QString &tag) {
            const QList<TimelineWindow *> windows = windowsNow();
            *lines << QStringLiteral("%1 timelineWindows=%2").arg(tag).arg(windows.size());
            for (int i = 0; i < windows.size(); ++i) {
                *lines += forWindow(*windows.at(i))
                              .debugMemorySnapshot(QStringLiteral("%1/window%2").arg(tag).arg(i));
            }
        };
        QTimer::singleShot(1200, &window, [&window, context, goals, lines, report, snapshot]() {
            if (goals != nullptr) {
                forGoalsPage(*goals).debugOpenTimeline(QStringLiteral("global-goal"));
            }
            QTimer::singleShot(400, &window, [&window, context, goals, lines, report, snapshot]() {
                snapshot(QStringLiteral("goalsFirst"));
                if (goals != nullptr) {
                    forGoalsPage(*goals).debugOpenTimeline(QStringLiteral("global-goal")); // 同一个目标再点一。
                }
                QTimer::singleShot(400, &window, [&window, context, lines, report, snapshot]() {
                    snapshot(QStringLiteral("goalsSecond"));
                    // 单窗口已经生效时再直接建一个：这是"多窗口各带一份缓存"的对照。
                    int existing = 0;
                    for (QWidget *top : QApplication::topLevelWidgets()) {
                        if (qobject_cast<TimelineWindow *>(top) != nullptr) {
                            ++existing;
                        }
                    }
                    if (existing < 2) {
                        auto *duplicate =
                            new TimelineWindow(*context, QStringLiteral("global-goal"),
                                               QStringLiteral("全局目标"));
                        duplicate->setAttribute(Qt::WA_DeleteOnClose);
                        duplicate->show();
                    }
                    QTimer::singleShot(600, &window, [&window, lines, report, snapshot]() {
                        snapshot(QStringLiteral("duplicateTwo"));
                        writeProbeReport(report, *lines);
                        QCoreApplication::exit(0);
                    });
                });
            });
        });
        return QApplication::exec();
    }


    // （跳过对话框，走按钮回调里的同一段代码），用于核对页面是否同步显示新子目标。
    const int setGoalArg = int(probeArgs.indexOf(QStringLiteral("--debug-set-goal")));
    if (setGoalArg >= 0 && setGoalArg + 1 < args.size()) {
        // 两个计时器都切到指定目标（仅换目标、不动计时状态）
        const QString goalId = args.at(setGoalArg + 1);
        window.sessions().at(jiwei::TimerKind::Pomodoro).setGoalId(goalId);
        window.sessions().at(jiwei::TimerKind::Timer).setGoalId(goalId);
    }
    // --debug-session-conflict <file>：端到端验证互斥**真的被拒**。
    //
    // 互斥口径本身有单测（`SessionConflictTest`，纯函数），但它测不到"注册表有没有把对侧
    // 接上去、开关方向对不对"——那正是这次重构动过的接线。这里把番茄钟在目标 A 上真的跑起来。
    // 再让计时器对**同一目标**开始，读 `togglePlayPause()` 的返回值与句柄是否真的没动。
    const int conflictArg = int(probeArgs.indexOf(QStringLiteral("--debug-session-conflict")));
    if (conflictArg >= 0 && conflictArg + 1 < args.size()) {
        const QString report = args.at(conflictArg + 1);
        QTimer::singleShot(1200, &window, [&window, report]() {
            QStringList lines;
            auto &pomodoro = window.sessions().at(jiwei::TimerKind::Pomodoro);
            auto &timer = window.sessions().at(jiwei::TimerKind::Timer);

            // 两边都切到目标 A（跨目标不互斥，所以这个设置很关键）
            pomodoro.setGoalId(QStringLiteral("goal-rust"));
            timer.setGoalId(QStringLiteral("goal-rust"));
            lines << QStringLiteral("goals pomodoro=%1 timer=%2")
                         .arg(pomodoro.goalId(), timer.goalId());

            // 番茄钟开始：应当成功（没有对侧在跑）
            lines << QStringLiteral("pomodoroStart=%1")
                         .arg(pomodoro.togglePlayPause().isEmpty() ? QStringLiteral("ok")
                                                                   : QStringLiteral("rejected"));
            lines << QStringLiteral("pomodoroActive=%1").arg(pomodoro.isHandleActive() ? 1 : 0);

            // 计时器对**同一目标**开始：应当被拒，且计时器不能真的跑起来
            const QString conflict = timer.togglePlayPause();
            lines << QStringLiteral("timerStart=%1")
                         .arg(conflict.isEmpty() ? QStringLiteral("ok") : QStringLiteral("rejected"));
            lines << QStringLiteral("timerActiveAfterReject=%1")
                         .arg(timer.isHandleActive() ? 1 : 0);
            lines << QStringLiteral("conflictText=%1").arg(conflict);

            // 反向验证"跨目标不互斥"：把计时器切到另一个目标，再开始应当成。
            timer.setGoalId(QStringLiteral("goal-fit"));
            lines << QStringLiteral("timerStartOtherGoal=%1")
                         .arg(timer.togglePlayPause().isEmpty() ? QStringLiteral("ok")
                                                                : QStringLiteral("rejected"));
            lines << QStringLiteral("timerActiveOnOtherGoal=%1")
                         .arg(timer.isHandleActive() ? 1 : 0);

            QFile out(report);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                out.write(lines.join(QLatin1Char('\n')).toUtf8());
                out.write("\n");
            }
            QCoreApplication::exit(0);
        });
        return QApplication::exec();
    }

    const int addChildArg = int(probeArgs.indexOf(QStringLiteral("--debug-add-child")));    if (addChildArg >= 0 && addChildArg + 1 < args.size()) {
        const QString childTitle = args.at(addChildArg + 1);
        QTimer::singleShot(900, [&window, childTitle]() {
            // 只对当前显示的页面执行（两页都构造了，避免重复添加）
            if (auto *timer = window.findChild<jiwei::TimerPage *>()) {
                if (timer->isVisible()) {
                    timer->debugAddChildGoal(childTitle);
                }
            }
            if (auto *pomodoro = window.findChild<jiwei::PomodoroPage *>()) {
                if (pomodoro->isVisible()) {
                    pomodoro->debugAddChildGoal(childTitle);
                }
            }
        });
    }
    // --debug-goals-add-child <parentId> <title>：目标页"添加子目标"路径（跳过对话框），
    // 用于核对在计时器/番茄钟当前目标下新建子目标后，两个页面是否同步显示为子目标。
    const int goalsAddChildArg = int(probeArgs.indexOf(QStringLiteral("--debug-goals-add-child")));
    if (goalsAddChildArg >= 0 && goalsAddChildArg + 2 < args.size()) {
        const QString parentId = args.at(goalsAddChildArg + 1);
        const QString childTitle = args.at(goalsAddChildArg + 2);
        QTimer::singleShot(900, [&window, parentId, childTitle]() {
            if (auto *goals = window.findChild<jiwei::GoalsPage *>()) {
                forGoalsPage(*goals).debugAddSubgoal(parentId, childTitle);
            }
        });
    }

    // --debug-expand-goals：交互式运行也把目标页全部展开（调试用）
    if (probeArgs.has(QStringLiteral("--debug-expand-goals"))) {
        QTimer::singleShot(1500, [&window]() {
            if (auto *goals = window.findChild<jiwei::GoalsPage *>()) {
                forGoalsPage(*goals).debugExpandAll();
            }
        });
    }
    // --debug-page-timing <file>：量启动首帧、四页构造与每次侧栏切换的耗时。
    // 切换走真实的 showPage，再把"同步 showEvent / 事件循环收敛 / 强制重绘"拆开；
    // 页面自己记 showEvent 里取数/建卡那一段（StatsPage/GoalsPage/SettingsPage）。
    const int pageTimingArg = int(probeArgs.indexOf(QStringLiteral("--debug-page-timing")));
    if (pageTimingArg >= 0 && pageTimingArg + 1 < args.size()) {
        window.debugPageTiming(args.at(pageTimingArg + 1));
        return QApplication::exec();
    }

    // --grab-page <file>：把统计/设置页完整内容（含滚动区）离屏渲染为 PNG 后退出（截图脚本用）
    const int grabArg = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
    if (grabArg >= 0 && grabArg + 1 < args.size()) {
        // `--show` 的窗口组已经负责抓图与退出（它自己起了一个定时器）。这里若再起
        // 第二个 `QApplication::exec()`，`quit()` 退的是另一个循环，另一个还在跑——
        // `--show report --grab-page` 因此会间歇性卡在退出阶段。窗口组优先。
        if (probeArgs.has(QStringLiteral("--show"))) {
            return -1;
        }
        const QString file = args.at(grabArg + 1);
        // 与 --page 参数对应：避免 findChild 命中未显示的页面
        const int pageArg2 = int(probeArgs.indexOf(QStringLiteral("--page")));
        const QString pageName = (pageArg2 >= 0 && pageArg2 + 1 < args.size())
                                     ? args.at(pageArg2 + 1)
                                     : QString();
        // --expand-goals：先展开全部目标再截（调试/截图用，验证子目标缩进）。
        // 独立的更早定时器：refresh 的布局激活依赖事件循环，必须与 2000ms 的截图
        // 之间留出事件循环间隔，同拍执行会截到布局生效前的空列表。
        if (pageName == QStringLiteral("goals")
            && probeArgs.has(QStringLiteral("--expand-goals"))) {
            QTimer::singleShot(1200, [&window]() {
                if (jiwei::GoalsPage *goalsPage = window.findChild<jiwei::GoalsPage *>()) {
                    forGoalsPage(*goalsPage).debugExpandAll();
                }
            });
        }
        QTimer::singleShot(2000, [&window, &file, &pageName, &args, &probeArgs]() {
            // --show timeline|quick|report 已经由上面 --show 分支里的延时抓取负责
            //（它会保存并退出）；这里必须先返回，否则会抢先抓主窗口并退出。
            const int showIndex = int(probeArgs.indexOf(QStringLiteral("--show")));
            const QString shownName = (showIndex >= 0 && showIndex + 1 < args.size())
                                          ? args.at(showIndex + 1)
                                          : QString();
            if (shownName == QStringLiteral("timeline") || shownName == QStringLiteral("quick")
                || shownName == QStringLiteral("report") || shownName == QStringLiteral("board")
                || pageName == QStringLiteral("report")) {
                return;
            }
            // --grab-repeat <n> <间隔ms>：连续抓 n 张（<file> 是第 1 张，之后是 <file>.2 …），
            // 抓完继续跑、由最后一张收尾退出。
            //
            // 用途与 --debug-dump-repeat 同：核对「页面开着时数据变了会不会自己刷新」—。
            // 进程外改数据文件的脚本与这段时间重叠，比较第 1 张与最后一张即可判定。
            const int grabRepeatArg = int(probeArgs.indexOf(QStringLiteral("--grab-repeat")));
            int grabCount = 1;
            int grabInterval = 700;
            if (grabRepeatArg >= 0 && grabRepeatArg + 2 < args.size()) {
                grabCount = qMax(1, args.at(grabRepeatArg + 1).toInt());
                grabInterval = qMax(50, args.at(grabRepeatArg + 2).toInt());
            }
            const auto grabOnce = [&window, pageName](const QString &target) {
                screen::grabPageContent(window, pageName, target);
            };
            grabOnce(file);
            if (grabCount > 1) {
                auto *repeater = new QTimer(&window);
                repeater->setInterval(grabInterval);
                auto *tick = new int(2);
                QObject::connect(repeater, &QTimer::timeout, &window,
                                 [file, repeater, tick, grabCount, grabOnce]() {
                                     if (*tick > grabCount) {
                                         repeater->stop();
                                         QCoreApplication::exit(0);
                                         return;
                                     }
                                     grabOnce(screen::repeatFileName(file, *tick));
                                     ++(*tick);
                                 });
                repeater->start();
                return;
            }
            // --debug-dump-deltas：把四张今日卡片的「与昨天相比」副标题写进 <png>.deltas.txt。
            // 截图能看出"字长什么样"，但看不出"渲染出来的是哪个分支"（升/降/持平三条文案
            // 只在特定数据下出现），这个入口把那一层变成可核对。
            if (pageName == QStringLiteral("stats")
                && probeArgs.has(QStringLiteral("--debug-dump-deltas"))) {
                if (jiwei::StatsPage *stats = window.findChild<jiwei::StatsPage *>()) {
                    QFile dump(file + QStringLiteral(".deltas.txt"));
                    if (dump.open(QIODevice::WriteOnly | QIODevice::Text)) {
                        const auto dumpOne = [&dump](const char *name, QLabel *label) {
                            dump.write(QStringLiteral("%1 = %2\n")
                                           .arg(QString::fromLatin1(name),
                                                label != nullptr ? label->text()
                                                                 : QStringLiteral("<null>"))
                                           .toUtf8());
                        };
                        dumpOne("pomodoroCount",
                                stats->findChild<QLabel *>(QStringLiteral("todayPomodorosChange")));
                        dumpOne("focusHours",
                                stats->findChild<QLabel *>(QStringLiteral("todayHoursChange")));
                        dumpOne("fragmentCount",
                                stats->findChild<QLabel *>(QStringLiteral("todayFragmentsChange")));
                        dumpOne("fragmentHours", stats->findChild<QLabel *>(
                                                     QStringLiteral("todayFragmentHoursChange")));
                    }
                }
            }
            QCoreApplication::exit(0);
        });
        return QApplication::exec();
    }
    return -1;
}

} // namespace probes
} // namespace jiwei
