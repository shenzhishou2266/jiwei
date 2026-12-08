#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowWidget(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    Q_UNUSED(state);
        if (args.at(showArg + 1) == QStringLiteral("widget")) {
            window.toggleWidgetWindow();
            // --debug-widget-trace <file>：设了才把目标菜单坐标/选中结果落盘
            {
                const int traceArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-trace")));
                if (traceArg >= 0 && traceArg + 1 < args.size()) {
                    if (auto *widget = window.widgetWindow()) {
                        widget->setTracePath(args.at(traceArg + 1));
                    }
                }
            }
            // --widget-collapse：收起一次（核对 430→220 与右栏显隐、左栏是否居中）
            // 可配 --widget-shot <png>：小组件是独立顶层窗，--grab-page 抓的是主窗口。
            const int widgetDumpArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-widget")));
            // --widget-hours：把读数换成带小时位的形态（01:23:45），用来核对展开钮让位。
            // 放在收起之前，所以配不配 --widget-collapse 都能用。
            if (probeArgs.has(QStringLiteral("--widget-hours"))) {
                QTimer::singleShot(700, &window, [&window]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugShowHoursReading();
                    }
                });
            }
            if (probeArgs.has(QStringLiteral("--widget-collapse"))) {
                QTimer::singleShot(900, &window, [&window]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugToggleExpanded();
                    }
                });
                const int collapseShotArg = int(probeArgs.indexOf(QStringLiteral("--widget-shot")));
                if (collapseShotArg >= 0 && collapseShotArg + 1 < args.size()) {
                    // 等收起动画（200ms）跑完再。
                    const QString shot = args.at(collapseShotArg + 1);
                    QTimer::singleShot(1500, &window, [&window, shot]() {
                        if (auto *widget = window.widgetWindow()) {
                            widget->grab().save(shot);
                        }
                        QCoreApplication::exit(0);
                    });
                    return QApplication::exec();
                }
            }
            // --widget-goal-menu：打开目标选择菜单（核对菜单样式/暗色文字可读性）
            if (probeArgs.has(QStringLiteral("--widget-goal-menu"))) {
                QTimer::singleShot(900, &window, [&window]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugOpenGoalMenu();
                    }
                });
            }
            // --debug-widget-real-pick <n>：真实点击目标按钮 + 真实点菜单第 n 个可点项
            // （n=0 是"无目标"，1 是第一个真目标…），把结果写进 --debug-dump-widget 的文本
            const int realPickArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-real-pick")));
            if (realPickArg >= 0 && realPickArg + 1 < args.size()) {
                const int pickIndex = args.at(realPickArg + 1).toInt();
                QTimer::singleShot(700, &window, [&window]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugClickGoalButton(); // 打开菜单后阻塞在 exec
                    }
                });
                const QString pickResult = (realPickArg + 2 < args.size()
                                            && !args.at(realPickArg + 2).startsWith(QLatin1Char('-')))
                                               ? args.at(realPickArg + 2)
                                               : QString();
                QTimer::singleShot(1100, &window, [&window, pickIndex, pickResult]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugClickActiveMenuItem(pickIndex, pickResult);
                    }
                });
            }            // --debug-widget-pick-twice a,b <file>：同进程连续选两次目。
            const int pickTwiceArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-pick-twice")));
            if (pickTwiceArg >= 0 && pickTwiceArg + 2 < args.size()) {
                const QStringList idx = args.at(pickTwiceArg + 1).split(QLatin1Char(','));
                const int first = idx.value(0).toInt();
                const int second = idx.value(1).toInt();
                const QString twiceFile = args.at(pickTwiceArg + 2);
                QTimer::singleShot(800, &window, [&window, first, second, twiceFile]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugPickTwice(first, second, twiceFile);
                    } else {
                        QCoreApplication::exit(0);
                    }
                });
                return QApplication::exec();
            }
            // --debug-widget-timer-seed <file>：切计时器模式 + 选目标，写"秒表 vs 累计时长"
            // 可配 --widget-shot <png>：小组件是独立顶层窗，--grab-page 抓的是主窗口，
            // 要看清"小组件上真的显示了累计时长"得单独截它。
            const int timerSeedArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-timer-seed")));
            if (timerSeedArg >= 0 && timerSeedArg + 1 < args.size()) {
                const QString seedFile = args.at(timerSeedArg + 1);
                const int shotArg = int(probeArgs.indexOf(QStringLiteral("--widget-shot")));
                const QString shotFile = (shotArg >= 0 && shotArg + 1 < args.size())
                                             ? args.at(shotArg + 1)
                                             : QString();
                QTimer::singleShot(900, &window, [&window, seedFile, shotFile]() {
                    if (auto *widget = window.widgetWindow()) {
                        // 主页要停在计时器页上：可见页才会真的重绘，读到的渲染值才有意。
                        window.showHomeTimerMode(false);
                        // quitWhenDone=false：下面还要在同一拍读主页读数，读完一起退。
                        widget->debugTimerSeedProbe(seedFile, false);
                        // 反方向（小组。。主页）：`goalChanged` 是同。emit，所以这。
                        // 读到新。= 页面当拍就跟上了；读的是页面**渲染。*，不是句柄。
                        if (window.homePage() != nullptr) {
                            if (auto *timerPage = window.homePage()->timerPage()) {
                                QFile out(seedFile);
                                if (out.open(QIODevice::Append | QIODevice::Text)) {
                                    QTextStream s(&out);
                                    s << "计时器页显示总秒。"
                                      << timerPage->debugDisplayedTotalSeconds() << "\n";
                                    s.flush();
                                }
                            }
                        }
                        if (!shotFile.isEmpty()) {
                            widget->grab().save(shotFile);
                        }
                        QCoreApplication::exit(0);
                    } else {
                        QCoreApplication::exit(0);
                    }
                });
                return QApplication::exec();
            }
            // --debug-widget-goal-sync <file>：小组件换目标后，**同一次调用里**立刻读回
            // 页面上的目标名标签。用来钉住"小组件 → 页面"这一条反向同步：
            // `goalChanged` 是同步 emit，所以这里读到一致 = 页面当拍就刷新了；
            // 若只读到空/旧值，说明页面还在等自己下一次 1s tick（延迟来源）。
            const int goalSyncArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-goal-sync")));
            if (goalSyncArg >= 0 && goalSyncArg + 1 < args.size()) {
                const QString syncOut = args.at(goalSyncArg + 1);
                QTimer::singleShot(900, &window, [&window, syncOut]() {
                    auto *widget = window.widgetWindow();
                    if (widget == nullptr || window.homePage() == nullptr) {
                        QCoreApplication::exit(0);
                        return;
                    }
                    // 两个页面各有一个 `goalNameLabel`，必须按页面取——按名字 findChild
                    // 只会拿到先建的那个，容易读错页（小组件默认在番茄钟模式）。
                    const auto labelText = [](QWidget *page) {
                        if (page == nullptr) {
                            return QStringLiteral("<no page>");
                        }
                        const QLabel *label =
                            page->findChild<QLabel *>(QStringLiteral("goalNameLabel"));
                        return label != nullptr ? label->text() : QStringLiteral("<未找到标签>");
                    };
                    QWidget *pomodoro = window.homePage()->pomodoroPage();
                    QWidget *timer = window.homePage()->timerPage();
                    const QString pomodoroBefore = labelText(pomodoro);
                    const QString timerBefore = labelText(timer);

                    widget->debugPickFirstGoal(); // 小组件换目标（内部 emit goalChanged，同步）

                    QFile out(syncOut);
                    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                        QTextStream s(&out);
                        s << "小组件目标按钮='" << widget->debugGoalButtonText() << "'\n";
                        s << "番茄钟页：前='" << pomodoroBefore << "' 后（同一拍）='"
                          << labelText(pomodoro) << "'\n";
                        s << "计时器页：前='" << timerBefore << "' 后（同一拍）='" << labelText(timer)
                          << "'\n";
                        s.flush();
                    }
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-widget-mode-sync <file>：来回切模式，量目标按钮有没有跟着。
            const int modeSyncArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-mode-sync")));
            if (modeSyncArg >= 0 && modeSyncArg + 1 < args.size()) {
                const QString modeFile = args.at(modeSyncArg + 1);
                QTimer::singleShot(800, &window, [&window, modeFile]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugModeSyncProbe(modeFile);
                    } else {
                        QCoreApplication::exit(0);
                    }
                });
                return QApplication::exec();
            }            // --debug-widget-pick-menu：合成点击一次目标菜单项（量"选了目标却不显示"）
            // 配 --pick-no-goal 时点的是第一项"无目标"
            if (probeArgs.has(QStringLiteral("--debug-widget-pick-menu"))) {
                const bool pickNoGoal = probeArgs.has(QStringLiteral("--pick-no-goal"));
                QTimer::singleShot(400, &window, [&window, pickNoGoal]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugPickGoalMenu(pickNoGoal);
                    }
                });
            }
            // --widget-pick-goal：先选第一个进行中目标（核对目标按钮文字）
            if (probeArgs.has(QStringLiteral("--widget-pick-goal"))) {
                QTimer::singleShot(600, &window, [&window]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugPickFirstGoal();
                    }
                });
            }
            // --debug-widget-reset-sync <file>：量"小组件重置 → 主页面刷新"的延迟
            const int resetSyncArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-reset-sync")));
            if (resetSyncArg >= 0 && resetSyncArg + 1 < args.size()) {
                const QString resetFile = args.at(resetSyncArg + 1);
                QTimer::singleShot(1200, &window, [&window, resetFile]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugResetSyncProbe(resetFile);
                    } else {
                        QCoreApplication::exit(0);
                    }
                });
                return QApplication::exec();
            }            // --debug-widget-sync <file>：量小组件显示与核心状态的时间偏差
            // （核心状态由主页面的 1s 定时器推进，小组件只读）
            const int widgetSyncArg = int(probeArgs.indexOf(QStringLiteral("--debug-widget-sync")));
            if (widgetSyncArg >= 0 && widgetSyncArg + 1 < args.size()) {
                const QString syncFile = args.at(widgetSyncArg + 1);
                QTimer::singleShot(1200, &window, [&window, syncFile]() {
                    if (auto *widget = window.widgetWindow()) {
                        widget->debugSyncProbe(syncFile);
                    } else {
                        QCoreApplication::exit(0);
                    }
                });
                return QApplication::exec();
            }
            if (widgetDumpArg >= 0 && widgetDumpArg + 1 < args.size()) {
                const QString dumpFile = args.at(widgetDumpArg + 1);
                // 收起动画 200ms，等它跑完再。
                // --debug-dump-delay <ms>：覆盖默认的抓取延时（真实鼠标点击这类慢流程要用）
                const int dumpDelayArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-delay")));
                const int dumpDelay =
                    (dumpDelayArg >= 0 && dumpDelayArg + 1 < args.size())
                        ? args.at(dumpDelayArg + 1).toInt()
                        : (probeArgs.has(QStringLiteral("--widget-collapse")) ? 1600 : 900);
                QTimer::singleShot(dumpDelay,
                                   &window, [&window, dumpFile, &args, &probeArgs]() {
                                       if (auto *widget = window.widgetWindow()) {
                                           widget->dumpGeometry(dumpFile);
                                       } else {
                                           QFile out(dumpFile);
                                           if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                               out.write("widget=null\n");
                                           }
                                       }
                                       // --debug-dump-repeat <n> <间隔ms>：与时间线那条同款。
                                       // 核对"窗口开着时设置/数据变了会不会自己跟上"要靠它：
                                       // 一次性的 dump 抓不到那个时序（进程早就退了）。
                                       const int repeatArg =
                                           int(probeArgs.indexOf(QStringLiteral("--debug-dump-repeat")));
                                       if (repeatArg >= 0 && repeatArg + 2 < args.size()) {
                                           const int count = qMax(1, args.at(repeatArg + 1).toInt());
                                           const int interval =
                                               qMax(50, args.at(repeatArg + 2).toInt());
                                           if (count > 1) {
                                               auto *repeater = new QTimer(&window);
                                               repeater->setInterval(interval);
                                               auto *tick = new int(2);
                                               QObject::connect(
                                                   repeater, &QTimer::timeout, &window,
                                                   [&window, dumpFile, repeater, tick, count]() {
                                                       if (*tick > count) {
                                                           repeater->stop();
                                                           QCoreApplication::exit(0);
                                                           return;
                                                       }
                                                       if (auto *widget =
                                                               window.widgetWindow()) {
                                                           widget->dumpGeometry(screen::repeatFileName(
                                                               dumpFile, *tick));
                                                       }
                                                       ++(*tick);
                                                   });
                                               repeater->start();
                                               return;
                                           }
                                       }
                                       QCoreApplication::exit(0);
                                   });
                return QApplication::exec();
            }
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
