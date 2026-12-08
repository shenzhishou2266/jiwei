#include "probes/ProbeDiagnostics.h"
#include "probes/AlarmProbes.h"
#include "probes/PagePerfProbes.h"

#include "probes/RunContext.h"

#include "MainWindow.h"
#include "appcontext.h"
#include "data/DataChange.h" // Watcher / DataPaths
#include "data/Settings.h"
#include "dictation/Engine.h"
#include "dictation/Service.h"
#include "pages/HomePage.h"
#include "pages/PomodoroPage.h"
#include "pages/SettingsPage.h"
#include "probes/ProbeArgs.h"
#include "probes/ProbeReport.h"
#include "probes/ProcessMemory.h"
#include "session/SessionController.h"
#include "session/SessionRegistry.h"
#include "theme/Theme.h"
#include "windows/QuickTimelineInputWindow.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QPixmap>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QVector>

#include <cstdio>
#include <functional>

#include <jiwei_ffi.h>

namespace jiwei
{
namespace probes
{
namespace
{

/// `--debug-clock-gate` 的五段时序（空闲 / 隐藏页开始 / 切回 / 暂停恢复 / 自然完成）。
/// 报告字段与阈值是端到端脚本的断言对象，搬家时逐字保留（见原实现注释）。
void runClockGateProbe(MainWindow &window, const QString &report, int idleSeconds)
{
    auto *lines = new QStringList;
    auto *baseWake = new quint64(0);
    auto *baseTick = new quint64(0);
    auto *phaseTick = new quint64(0);

    const auto writeAndQuit = [lines, report]() {
        writeProbeReport(report, *lines);
        QCoreApplication::exit(0);
    };

    QTimer::singleShot(300, &window, [&window, lines, baseWake, baseTick, phaseTick,
                                     idleSeconds, writeAndQuit]() {
        SessionRegistry &sessions = window.sessions();
        *baseWake = sessions.clockWakeups();
        *baseTick = sessions.clockTicks();
        lines->append(QStringLiteral("idleSeconds=%1 startWakeups=%2 startTicks=%3")
                          .arg(idleSeconds)
                          .arg(*baseWake)
                          .arg(*baseTick));

        QTimer::singleShot(idleSeconds * 1000, &window,
                           [&window, lines, baseWake, baseTick, phaseTick, writeAndQuit]() {
            SessionRegistry &sessions = window.sessions();
            const bool anyActive = sessions.at(TimerKind::Pomodoro).isHandleActive()
                                   || sessions.at(TimerKind::Timer).isHandleActive();
            lines->append(QStringLiteral("idle idleWakeups=%1 idleTicks=%2 clockRunning=%3 "
                                         "active=%4")
                              .arg(sessions.clockWakeups() - *baseWake)
                              .arg(sessions.clockTicks() - *baseTick)
                              .arg(sessions.clockRunning() ? 1 : 0)
                              .arg(anyActive ? 1 : 0));

            // 把番茄钟页藏起来（切到计时器页）。页面不可见时只记脏，不渲染。
            if (window.homePage()->mode() == HomeMode::Pomodoro) {
                window.homePage()->switchTimerMode();
            }
            auto *pomodoroPage = window.homePage()->pomodoroPage();
            lines->append(QStringLiteral("pageHiddenPomodoro=%1")
                              .arg(pomodoroPage->isVisible() ? 0 : 1));

            SessionController &pomodoro = sessions.at(TimerKind::Pomodoro);
            *phaseTick = sessions.clockTicks();
            const QString start = pomodoro.togglePlayPause();
            lines->append(QStringLiteral("pomodoroStart=%1 active=%2 clockRunning=%3")
                              .arg(start.isEmpty() ? QStringLiteral("ok")
                                                   : QStringLiteral("rejected"))
                              .arg(pomodoro.isHandleActive() ? 1 : 0)
                              .arg(sessions.clockRunning() ? 1 : 0));

            QTimer::singleShot(3200, &window,
                               [&window, lines, phaseTick, pomodoroPage, writeAndQuit]() {
                SessionRegistry &sessions = window.sessions();
                const quint64 delta = sessions.clockTicks() - *phaseTick;
                const SessionController &pomodoro = sessions.at(TimerKind::Pomodoro);
                const QString core =
                    QStringLiteral("%1:%2")
                        .arg(jiwei_pomodoro_minutes(window.handles().pomodoro), 2, 10,
                             QLatin1Char('0'))
                        .arg(jiwei_pomodoro_seconds(window.handles().pomodoro), 2, 10,
                             QLatin1Char('0'));
                const QString hiddenLabel = pomodoroPage->debugTimeText();
                lines->append(QStringLiteral("running3s tickDelta=%1 active=%2 clockRunning=%3 "
                                             "core=%4 hiddenLabel=%5")
                                  .arg(delta)
                                  .arg(pomodoro.isHandleActive() ? 1 : 0)
                                  .arg(sessions.clockRunning() ? 1 : 0)
                                  .arg(core, hiddenLabel));

                // 切回来：showEvent 必须当拍把隐藏期间攒下的脏补刷成当前值。
                if (window.homePage()->mode() != HomeMode::Pomodoro) {
                    window.homePage()->switchTimerMode();
                }
                const QString shownLabel = pomodoroPage->debugTimeText();
                lines->append(QStringLiteral("showAgain shown=%1 label=%2 core=%3 match=%4")
                                  .arg(pomodoroPage->isVisible() ? 1 : 0)
                                  .arg(shownLabel, core)
                                  .arg(shownLabel == core ? 1 : 0));

                // 暂停 → 时钟真的停。
                *phaseTick = sessions.clockTicks();
                window.sessions().at(TimerKind::Pomodoro).togglePlayPause();
                lines->append(QStringLiteral("pause clockRunning=%1")
                                  .arg(sessions.clockRunning() ? 1 : 0));
                QTimer::singleShot(1500, &window,
                                   [&window, lines, phaseTick, writeAndQuit]() {
                    SessionRegistry &sessions = window.sessions();
                    lines->append(QStringLiteral("pause1.5s tickDelta=%1 active=%2 "
                                                 "clockRunning=%3")
                                      .arg(sessions.clockTicks() - *phaseTick)
                                      .arg(sessions.at(TimerKind::Pomodoro).isHandleActive() ? 1 : 0)
                                      .arg(sessions.clockRunning() ? 1 : 0));

                    // 再开始 → 时钟恢复。
                    *phaseTick = sessions.clockTicks();
                    window.sessions().at(TimerKind::Pomodoro).togglePlayPause();
                    lines->append(QStringLiteral("resume clockRunning=%1")
                                      .arg(sessions.clockRunning() ? 1 : 0));
                    QTimer::singleShot(2200, &window,
                                       [&window, lines, phaseTick, writeAndQuit]() {
                        SessionRegistry &sessions = window.sessions();
                        lines->append(QStringLiteral("resume2.2s tickDelta=%1 active=%2 "
                                                     "clockRunning=%3")
                                          .arg(sessions.clockTicks() - *phaseTick)
                                          .arg(sessions.at(TimerKind::Pomodoro).isHandleActive() ? 1
                                                                                                 : 0)
                                          .arg(sessions.clockRunning() ? 1 : 0));

                        // 停止 → 时钟仍停。
                        *phaseTick = sessions.clockTicks();
                        sessions.at(TimerKind::Pomodoro).stopAndRecord();
                        lines->append(QStringLiteral("stop clockRunning=%1")
                                          .arg(sessions.clockRunning() ? 1 : 0));
                        QTimer::singleShot(1200, &window,
                                           [&window, lines, phaseTick, writeAndQuit]() {
                            SessionRegistry &sessions = window.sessions();
                            lines->append(QStringLiteral("stop1.2s tickDelta=%1 active=%2 "
                                                         "clockRunning=%3")
                                              .arg(sessions.clockTicks() - *phaseTick)
                                              .arg(sessions.at(TimerKind::Pomodoro).isHandleActive()
                                                           ? 1
                                                           : 0)
                                              .arg(sessions.clockRunning() ? 1 : 0));

                            // 自然完成：倒计时拨到 2 秒，跑完后时钟应停、完成计数 +1、
                            // sessions.json 至少变大（记录仍走原路径）。
                            QString dataPath = Settings::instance().dataStoragePath();
                            if (dataPath.isEmpty()) {
                                dataPath = qEnvironmentVariable("APPDATA")
                                           + QStringLiteral("/积微");
                            }
                            const QString sessionsPath =
                                dataPath + QStringLiteral("/sessions.json");
                            const qint64 bytesBefore = QFileInfo(sessionsPath).size();

                            TimerHandles &handles = window.handles();
                            jiwei_timer_switch_to_countdown(handles.timer);
                            jiwei_timer_set_countdown_time(handles.timer, 0, 0, 0, 2);
                            jiwei_timer_set_current_time(handles.timer, 0, 0, 0, 2);
                            sessions.refreshClock();
                            SessionController &timer = sessions.at(TimerKind::Timer);
                            const QString timerStart = timer.togglePlayPause();
                            lines->append(QStringLiteral("countdown2s start=%1 clockRunning=%2")
                                              .arg(timerStart.isEmpty()
                                                       ? QStringLiteral("ok")
                                                       : QStringLiteral("rejected"))
                                              .arg(sessions.clockRunning() ? 1 : 0));

                            QTimer::singleShot(4500, &window,
                                               [&window, lines, sessionsPath, bytesBefore,
                                                writeAndQuit]() {
                                SessionRegistry &sessions = window.sessions();
                                const SessionController &timer =
                                    sessions.at(TimerKind::Timer);
                                const RecordSessionStats recordStats =
                                    window.sessionSink().lastRecordStats();
                                lines->append(
                                    QStringLiteral("completion active=%1 clockRunning=%2 "
                                                   "naturalCompletions=%3 sessionsBytesBefore=%4 "
                                                   "sessionsBytesAfter=%5 recorded=%6 "
                                                   "recordSessionMicros=%7 "
                                                   "goalsSnapshotHits=%8 goalsSnapshotMisses=%9 "
                                                   "goalsParses=%10")
                                        .arg(timer.isHandleActive() ? 1 : 0)
                                        .arg(sessions.clockRunning() ? 1 : 0)
                                        .arg(timer.naturalCompletions())
                                        .arg(bytesBefore)
                                        .arg(QFileInfo(sessionsPath).size())
                                        .arg(QFileInfo(sessionsPath).size() > bytesBefore ? 1
                                                                                         : 0)
                                        .arg(recordStats.micros)
                                        .arg(recordStats.snapshotHits)
                                        .arg(recordStats.snapshotMisses)
                                        .arg(recordStats.goalsParses));

                                // 记录之后再用 AppContext 的新指纹读一次：应直接命中快照
                                // （下一次读者不再解析 goals.json）。这一读是探针自己的验证，
                                // 不改记录路径。
                                const QByteArray goalsPath =
                                    window.context().goalsPath.toUtf8();
                                const QByteArray goalsStamp = window.context().goalsStamp;
                                quint64 hitsBefore = 0;
                                quint64 missesBefore = 0;
                                quint64 entries = 0;
                                jiwei_goals_snapshot_stats(&hitsBefore, &missesBefore, &entries);
                                jiwei_goals_handle *reload = jiwei_goals_load_stamped(
                                    goalsPath.constData(), goalsStamp.constData());
                                const bool reloadOk = reload != nullptr;
                                jiwei_goals_free(reload);
                                quint64 hitsAfter = 0;
                                quint64 missesAfter = 0;
                                jiwei_goals_snapshot_stats(&hitsAfter, &missesAfter, &entries);
                                lines->append(
                                    QStringLiteral("goalsReadAfterRecord handle=%1 "
                                                   "snapshotHits=%2 snapshotMisses=%3")
                                        .arg(reloadOk ? 1 : 0)
                                        .arg(hitsAfter - hitsBefore)
                                        .arg(missesAfter - missesBefore));
                                writeAndQuit();
                            });
                        });
                    });
                });
            });
        });
    });
}


/// 跑事件循环直到条件成立或超时。探针进程还没进主循环，所以这里自己转；
/// `processEvents(AllEvents, 20)` 在没有事件时会最多等 20ms，不会烧满一个核。
bool pumpUntil(const std::function<bool()> &done, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

/// `--debug-datachange-watch <报告> [goalsBytes]`：候选 12 的判据夹具。
///
/// 全部在临时目录里：goals.json 默认 6.9 MB（内容不必是合法 JSON，`stampOf()` 只读字节），
/// 另三份很小。步骤与生产同形：
///   1. `setPaths()`（整份对齐基线）；起跳；
///   2. 写一次 settings.json，再按 `Settings::onChanged` 的做法 `rebase(settings)`；
///      等事件闸门派出的那一拍落地 → 报 goals.json **真读了几次**；
///   3. 外部改 goals.json → 等 `dataChangedPaths` 真的报出 goals → 报读次数/耗时。
void runDataChangeWatchProbe(const QString &report, qint64 goalsBytes)
{
    auto *lines = new QStringList;
    auto *dir = new QTemporaryDir; // 探针进程随即退出；目录与对象活到退出即可
    if (!dir->isValid()) {
        lines->append(QStringLiteral("error=temporary-dir"));
        writeProbeReport(report, *lines);
        return;
    }
    const QString goals = dir->filePath(QStringLiteral("goals.json"));
    const QString sessions = dir->filePath(QStringLiteral("sessions.json"));
    const QString settings = dir->filePath(QStringLiteral("settings.json"));
    const QString alarms = dir->filePath(QStringLiteral("alarms.json"));
    {
        QFile file(goals);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QByteArray(goalsBytes, 'g'));
        }
    }
    const auto writeSmall = [](const QString &path, const QByteArray &bytes) {
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(bytes);
        }
    };
    writeSmall(sessions, QByteArrayLiteral("[]"));
    writeSmall(settings, QByteArrayLiteral("{}"));
    writeSmall(alarms, QByteArrayLiteral("[]"));

    auto *watcher = new Watcher;
    watcher->setPaths(DataPaths{goals, sessions, settings, alarms});
    lines->append(QStringLiteral("gate=%1 goalsBytes=%2 files=%3")
                      .arg(watcher->eventGateActive() ? 1 : 0)
                      .arg(QFileInfo(goals).size())
                      .arg(watcher->paths().size()));
    lines->append(QStringLiteral("baseline goalsReads=%1 sessionsReads=%2 settingsReads=%3 "
                                 "alarmsReads=%4 stampCount=%5 fileEvents=%6 dirEvents=%7")
                      .arg(watcher->readCount(goals))
                      .arg(watcher->readCount(sessions))
                      .arg(watcher->readCount(settings))
                      .arg(watcher->readCount(alarms))
                      .arg(watcher->stampCount())
                      .arg(watcher->fileEventCount())
                      .arg(watcher->directoryEventCount()));

    watcher->start();
    // 等订阅线程真正起来一拍（与生产里的启动顺序无关，只为让第一次写的事件不落空）。
    pumpUntil([]() { return false; }, 50);

    // ---- 场景 1：写一次 settings.json ----
    const quint64 goalsBefore = watcher->readCount(goals);
    const quint64 sessionsBefore = watcher->readCount(sessions);
    const quint64 settingsBefore = watcher->readCount(settings);
    const quint64 alarmsBefore = watcher->readCount(alarms);
    const quint64 stampsBefore = watcher->stampCount();
    const quint64 fileEventsBefore = watcher->fileEventCount();
    const quint64 dirEventsBefore = watcher->directoryEventCount();
    writeSmall(settings, QByteArrayLiteral("{\"probe\":1}"));
    // 与 `Settings::onChanged` 完全同一条：本进程刚写完，只对齐这一份。
    watcher->rebase(settings);
    const quint64 stampsAfterRebase = watcher->stampCount();
    // 事件 → 100ms 去抖 → 工作线程 → 回 GUI。等这一轮真的落地。
    const bool settingsPolled =
        pumpUntil([watcher, stampsAfterRebase]() {
            return watcher->stampCount() > stampsAfterRebase && !watcher->isPolling();
        },
                  3000);
    lines->append(
        QStringLiteral("settingsWrite goalsReads=%1 sessionsReads=%2 settingsReads=%3 "
                       "alarmsReads=%4 stampDelta=%5 lastHashMicros=%6 lastPollStamps=%7 "
                       "lastPollReuses=%8 pollSeen=%9 fileEvents=%10 dirEvents=%11")
            .arg(watcher->readCount(goals) - goalsBefore)
            .arg(watcher->readCount(sessions) - sessionsBefore)
            .arg(watcher->readCount(settings) - settingsBefore)
            .arg(watcher->readCount(alarms) - alarmsBefore)
            .arg(watcher->stampCount() - stampsBefore)
            .arg(watcher->lastHashMicros())
            .arg(watcher->lastPollStamps())
            .arg(watcher->lastPollReuses())
            .arg(settingsPolled ? 1 : 0)
            .arg(watcher->fileEventCount() - fileEventsBefore)
            .arg(watcher->directoryEventCount() - dirEventsBefore));

    // ---- 场景 2：外部改 goals.json，必须仍被检测到 ----
    bool goalsReported = false;
    const QMetaObject::Connection connection = QObject::connect(
        watcher, &Watcher::dataChangedPaths, watcher,
        [&goalsReported, &goals](const QVector<QString> &paths) {
            if (paths.contains(goals)) {
                goalsReported = true;
            }
        });
    const quint64 goalsBeforeExternal = watcher->readCount(goals);
    const quint64 settingsBeforeExternal = watcher->readCount(settings);
    const quint64 stampsBeforeExternal = watcher->stampCount();
    {
        QFile file(goals);
        if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
            file.write("x", 1); // 尺寸/时间一定变，事件路径就是 goals.json
        }
    }
    const bool detected = pumpUntil([&goalsReported]() { return goalsReported; }, 3000);
    QObject::disconnect(connection);
    lines->append(
        QStringLiteral("externalGoals detected=%1 goalsReads=%2 settingsReads=%3 "
                       "stampDelta=%4 lastHashMicros=%5 lastPollStamps=%6 lastPollReuses=%7")
            .arg(detected ? 1 : 0)
            .arg(watcher->readCount(goals) - goalsBeforeExternal)
            .arg(watcher->readCount(settings) - settingsBeforeExternal)
            .arg(watcher->stampCount() - stampsBeforeExternal)
            .arg(watcher->lastHashMicros())
            .arg(watcher->lastPollStamps())
            .arg(watcher->lastPollReuses()));

    watcher->stop();
    writeProbeReport(report, *lines);
}

} // namespace


int runDiagnosticsProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;

    // 闹钟那一册在 probes/AlarmProbes.cpp；未命中返回 -1，继续下面这组诊断。
    if (const int alarmExit = runAlarmProbes(ctx); alarmExit >= 0) {
        return alarmExit;
    }

    // --debug-report-perf <报告>：报表窗的搜索 / 排序 / 重画成本（候选 15）。
    const int reportPerfArg = int(probeArgs.indexOf(QStringLiteral("--debug-report-perf")));
    if (reportPerfArg >= 0 && reportPerfArg + 1 < args.size()) {
        return runReportPerfProbe(ctx, args.at(reportPerfArg + 1));
    }

    // --debug-settings-refresh <报告> [次数]：设置页留在后台时被信号打进来刷了几次。
    const int settingsRefreshArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-settings-refresh")));
    if (settingsRefreshArg >= 0 && settingsRefreshArg + 1 < args.size()) {
        int refreshIterations = 200;
        if (settingsRefreshArg + 2 < args.size()
            && !args.at(settingsRefreshArg + 2).startsWith(QLatin1String("--"))) {
            refreshIterations = qBound(1, args.at(settingsRefreshArg + 2).toInt(), 2000);
        }
        return runSettingsRefreshProbe(ctx, args.at(settingsRefreshArg + 1), refreshIterations);
    }

    // --debug-stats-hover <报告>：统计页热力图 / 周柱图的合成悬停（候选 04）。
    const int statsHoverArg = int(probeArgs.indexOf(QStringLiteral("--debug-stats-hover")));
    if (statsHoverArg >= 0 && statsHoverArg + 1 < args.size()) {
        return runStatsHoverProbe(ctx, args.at(statsHoverArg + 1));
    }

    // --debug-quick-open-timing <报告> [次数]（O2）：连续开 N 个快速记录窗，量
    // 构造 / show+布局 / 首帧 grab / 销毁四段耗时与每拍的 private；先量再决定要不要复用窗口。
    const int quickOpenArg = int(probeArgs.indexOf(QStringLiteral("--debug-quick-open-timing")));
    if (quickOpenArg >= 0 && quickOpenArg + 1 < args.size() && context != nullptr) {
        const QString report = args.at(quickOpenArg + 1);
        int iterations = 5;
        if (quickOpenArg + 2 < args.size()
            && !args.at(quickOpenArg + 2).startsWith(QLatin1String("--"))) {
            iterations = qBound(1, args.at(quickOpenArg + 2).toInt(), 20);
        }
        auto *lines = new QStringList;
        // 先让主窗的首帧/字体/插件跑完：否则第一拍的 showUs 会把启动噪声算进"快速窗首帧"。
        {
            QEventLoop settle;
            QTimer::singleShot(1200, &settle, &QEventLoop::quit);
            settle.exec();
        }
        qint64 firstConstructUs = 0;
        qint64 steadyConstructUs = 0;
        int steadyCount = 0;
        qint64 sumShowUs = 0;
        qint64 sumPaintUs = 0;
        qint64 sumDestroyUs = 0;
        int widgets = 0;

        for (int i = 1; i <= iterations; ++i) {
            const auto before = probes::processMemorySnapshot();
            QElapsedTimer timer;
            timer.start();
            auto *quick =
                new QuickTimelineInputWindow(*context, QStringLiteral("global-goal"));
            const qint64 constructUs = timer.nsecsElapsed() / 1000;
            timer.restart();
            quick->show();
            QCoreApplication::processEvents();
            const qint64 showUs = timer.nsecsElapsed() / 1000;
            widgets = quick->findChildren<QWidget *>().size();
            timer.restart();
            const QPixmap shot = quick->grab();
            const qint64 paintUs = timer.nsecsElapsed() / 1000;
            const auto open = probes::processMemorySnapshot();
            timer.restart();
            quick->close();
            delete quick;
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            const qint64 destroyUs = timer.nsecsElapsed() / 1000;
            const auto after = probes::processMemorySnapshot();

            lines->append(QStringLiteral(
                              "i=%1 widgets=%2 constructUs=%3 showUs=%4 paintUs=%5 destroyUs=%6 "
                              "privateBeforeMB=%7 privateOpenMB=%8 privateAfterMB=%9 shot=%10x%11")
                              .arg(i)
                              .arg(widgets)
                              .arg(constructUs)
                              .arg(showUs)
                              .arg(paintUs)
                              .arg(destroyUs)
                              .arg(before.privateBytes / 1048576.0, 0, 'f', 1)
                              .arg(open.privateBytes / 1048576.0, 0, 'f', 1)
                              .arg(after.privateBytes / 1048576.0, 0, 'f', 1)
                              .arg(shot.width())
                              .arg(shot.height()));
            if (i == 1) {
                firstConstructUs = constructUs;
            } else {
                steadyConstructUs += constructUs;
                ++steadyCount;
            }
            sumShowUs += showUs;
            sumPaintUs += paintUs;
            sumDestroyUs += destroyUs;
        }

        lines->prepend(QStringLiteral("iterations=%1").arg(iterations));
        lines->append(QStringLiteral("firstConstructUs=%1").arg(firstConstructUs));
        lines->append(QStringLiteral("steadyConstructUs=%1")
                          .arg(steadyCount > 0 ? steadyConstructUs / steadyCount : firstConstructUs));
        lines->append(QStringLiteral("avgShowUs=%1").arg(sumShowUs / iterations));
        lines->append(QStringLiteral("avgPaintUs=%1").arg(sumPaintUs / iterations));
        lines->append(QStringLiteral("avgDestroyUs=%1").arg(sumDestroyUs / iterations));
        lines->append(QStringLiteral("firstFrameUs=%1").arg(firstConstructUs + sumShowUs / iterations
                                                            + sumPaintUs / iterations));
        writeProbeReport(report, *lines);
        return 0;
    }

    // --debug-dictation-mem <报告>：量"模型装载 / 装载后 / 卸载"的进程内存与两段耗时。
    const int dictationMemArg = int(probeArgs.indexOf(QStringLiteral("--debug-dictation-mem")));
    if (dictationMemArg >= 0 && dictationMemArg + 1 < args.size()) {
        const QString report = args.at(dictationMemArg + 1);
        auto *lines = new QStringList;
        const dictation::ModelState state = dictation::Service::modelState();
        lines->append(QStringLiteral("modelState=%1").arg(dictation::modelStateName(state)));
        if (state != dictation::ModelState::Ready) {
            writeProbeReport(report, *lines);
            return 0;
        }

        dictation::DictationEngine *engine = dictation::Service::engine();
        engine->setIdleTimeout(0); // 探针自己控制卸载，不让空闲表插进来
        lines->append(probes::processMemoryLine(QStringLiteral("baseline")));

        QElapsedTimer loadTimer;
        loadTimer.start();
        QEventLoop loadLoop;
        QString loadError;
        QObject::connect(engine, &dictation::DictationEngine::loaded, &loadLoop,
                         [&loadLoop]() { loadLoop.quit(); });
        QObject::connect(engine, &dictation::DictationEngine::loadFailed, &loadLoop,
                         [&loadLoop, &loadError](dictation::EngineFailure failure,
                                                 const QString &detail) {
                             loadError = dictation::engineFailureName(failure)
                                         + QLatin1Char(':') + detail;
                             loadLoop.quit();
                         });
        QTimer::singleShot(30000, &loadLoop, &QEventLoop::quit);
        engine->ensureLoaded();
        if (!engine->isLoaded() && loadError.isEmpty()) {
            loadLoop.exec();
        }
        const qint64 loadMs = loadTimer.elapsed();
        lines->append(QStringLiteral("loadMs=%1").arg(loadMs));
        lines->append(QStringLiteral("loaded=%1").arg(engine->isLoaded() ? 1 : 0));
        if (!loadError.isEmpty()) {
            lines->append(QStringLiteral("loadError=%1").arg(loadError));
        }
        lines->append(probes::processMemoryLine(QStringLiteral("loaded")));

        QElapsedTimer unloadTimer;
        unloadTimer.start();
        QEventLoop unloadLoop;
        QObject::connect(engine, &dictation::DictationEngine::unloaded, &unloadLoop,
                         [&unloadLoop]() { unloadLoop.quit(); });
        QTimer::singleShot(10000, &unloadLoop, &QEventLoop::quit);
        engine->unload();
        unloadLoop.exec();
        const qint64 unloadMs = unloadTimer.elapsed();
        // 工作线程在 emit `unloaded` 之前会 reset 掉 recognizer；把 DeferredDelete 补跑一拍，
        // 免得把"还没轮到事件循环"读成"没释放"。
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        lines->append(QStringLiteral("unloadMs=%1").arg(unloadMs));
        lines->append(QStringLiteral("loadedAfterUnload=%1").arg(engine->isLoaded() ? 1 : 0));
        lines->append(probes::processMemoryLine(QStringLiteral("unloaded")));

        writeProbeReport(report, *lines);
        return 0;
    }

    // --debug-datachange-watch <file> [goalsBytes]：候选 12 的定向重读判据。
    // 写一次 settings.json 后 goals.json 的 `stampOf` 读取次数应为 0；外部改 goals 仍要报。
    const int dataChangeWatchArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-datachange-watch")));
    if (dataChangeWatchArg >= 0 && dataChangeWatchArg + 1 < args.size()) {
        qint64 goalsBytes = 6912 * 1024; // ≈6.9 MB（报告里的夹具大小）
        if (dataChangeWatchArg + 2 < args.size()
            && !args.at(dataChangeWatchArg + 2).startsWith(QLatin1String("--"))) {
            goalsBytes = qBound<qint64>(qint64(1024),
                                        args.at(dataChangeWatchArg + 2).toLongLong(),
                                        qint64(64) * 1024 * 1024);
        }
        runDataChangeWatchProbe(args.at(dataChangeWatchArg + 1), goalsBytes);
        return 0;
    }

    // --debug-watch-timing <file> [idleSeconds]：量"数据文件变更指纹"的一拍（ADR-0071/0076）。
    const int watchTimingArg = int(probeArgs.indexOf(QStringLiteral("--debug-watch-timing")));
    if (watchTimingArg >= 0 && watchTimingArg + 1 < args.size() && context != nullptr) {
        const QString report = args.at(watchTimingArg + 1);
        int idleSeconds = 0;
        if (watchTimingArg + 2 < args.size()) {
            idleSeconds = qMax(0, args.at(watchTimingArg + 2).toInt());
        }
        auto *watcher = new Watcher();
        watcher->setPaths(DataPaths{context->goalsPath, context->sessionsPath,
                                    Settings::filePath(), context->alarmsPath});
        auto *lines = new QStringList;
        lines->append(QStringLiteral("gate=%1").arg(watcher->eventGateActive() ? 1 : 0));
        auto *round = new int(0);
        auto *lastDispatchUs = new qint64(0);
        auto *timer = new QTimer(watcher);
        timer->setInterval(5);
        QObject::connect(timer, &QTimer::timeout, watcher,
                         [watcher, timer, lines, round, lastDispatchUs, report]() {
                             if (watcher->isPolling()) {
                                 return; // 上一轮还在工作线程里：等它落
                             }
                             if (*round > 0) {
                                 lines->append(QStringLiteral(
                                                   "poll=%1 dispatchUs=%2 hashUs=%3 stamps=%4")
                                                   .arg(*round)
                                                   .arg(*lastDispatchUs)
                                                   .arg(watcher->lastHashMicros())
                                                   .arg(watcher->stampCount()));
                             }
                             if (*round >= 3) {
                                 timer->stop();
                                 QFile out(report);
                                 if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                     out.write(lines->join(QLatin1Char('\n')).toUtf8());
                                     out.write("\n");
                                 }
                                 QCoreApplication::exit(0);
                                 return;
                             }
                             ++(*round);
                             QElapsedTimer dispatch;
                             dispatch.start();
                             watcher->pollAsync();
                             *lastDispatchUs = dispatch.nsecsElapsed() / 1000;
                         });
        if (idleSeconds > 0) {
            // 走生产起跳路径：事件闸门健康时这 60s 里 1s 定时器只检查订阅，不读文件。
            watcher->setInterval(1000);
            watcher->start();
            const quint64 baseline = watcher->stampCount();
            QTimer::singleShot(idleSeconds * 1000, watcher,
                               [watcher, lines, idleSeconds, baseline, timer]() {
                                   lines->append(QStringLiteral("idleSeconds=%1 idleStamps=%2")
                                                     .arg(idleSeconds)
                                                     .arg(watcher->stampCount() - baseline));
                                   watcher->stop();
                                   timer->start();
                               });
        } else {
            timer->start();
        }
        return QApplication::exec();
    }

    // --debug-clock-gate <file> [idleSeconds]：量"计时时钟只在有活的计时器时走"
    // （ADR-0077）。空闲阶段的验收线是 `idleWakeups=0 idleTicks=0`。
    const int clockGateArg = int(probeArgs.indexOf(QStringLiteral("--debug-clock-gate")));
    if (clockGateArg >= 0 && clockGateArg + 1 < args.size()) {
        int idleSeconds = 60;
        if (clockGateArg + 2 < args.size()) {
            idleSeconds = qMax(0, args.at(clockGateArg + 2).toInt());
        }
        runClockGateProbe(window, args.at(clockGateArg + 1), idleSeconds);
        return QApplication::exec();
    }

    // --debug-settings-dictation <报告> [png]：设置页 →「其它」→「语音听写」卡片的现状。
    const int settingsDictationArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-settings-dictation")));
    if (settingsDictationArg >= 0 && settingsDictationArg + 1 < args.size()) {
        const QString report = args.at(settingsDictationArg + 1);
        QString image;
        if (settingsDictationArg + 2 < args.size()
            && !args.at(settingsDictationArg + 2).startsWith(QLatin1String("--"))) {
            image = args.at(settingsDictationArg + 2);
        }
        // 走真实的导航（与 --page settings 同一入口；索引 3 = 设置页）。
        // 否则设置页没进 showEvent，内容不会挂进滚动区。
        QMetaObject::invokeMethod(&window, "showPage", Q_ARG(int, 3));
        QTimer::singleShot(1200, &window, [&window, report, image]() {
            if (auto *page = window.findChild<SettingsPage *>()) {
                page->debugDictationCard(report, image);
            }
            QCoreApplication::exit(0);
        });
        return QApplication::exec();
    }

    // --debug-settings-drag <file>：一次音量拖动改前/改后各写了几次、GUI 线程花了多久
    // （ADR-0085）。**会写盘**：设置被指到临时目录，退出即丢。
    const int dragArg = int(probeArgs.indexOf(QStringLiteral("--debug-settings-drag")));
    if (dragArg >= 0 && dragArg + 1 < args.size()) {
        const QString report = args.at(dragArg + 1);
        QTemporaryDir settingsDir;
        QStringList lines;
        if (!settingsDir.isValid()) {
            lines << QStringLiteral("error=temporary-dir");
        } else {
            const QString settingsFile = settingsDir.filePath(QStringLiteral("settings.json"));
            Settings::setFilePathProvider([settingsFile]() { return settingsFile; });
            Settings::instance().normalize(); // 先有文件，后面的写才是"合并写"

            const auto runFixture = [&lines, &settingsFile](const QString &name, int goalsBytes) {
                QTemporaryDir dataDir;
                const QString goals = dataDir.filePath(QStringLiteral("goals.json"));
                const QString sessions = dataDir.filePath(QStringLiteral("sessions.json"));
                {
                    QFile file(goals);
                    if (file.open(QIODevice::WriteOnly)) {
                        // 内容不必是合法 JSON：`stampOf()` 只读字节并算 FNV。
                        file.write(QByteArray(goalsBytes, 'g'));
                    }
                }
                {
                    QFile file(sessions);
                    if (file.open(QIODevice::WriteOnly)) {
                        file.write(QByteArrayLiteral("[]"));
                    }
                }
                const DataPaths paths{goals, sessions, settingsFile};

                // 改前：每格一次写 + 每写一次整轮 rebase。
                qint64 oldUs = 0;
                qint64 oldWrites = 0;
                int oldRebaseStamps = 0;
                qint64 oldRebaseUs = 0;
                {
                    Watcher oldWatcher;
                    oldWatcher.setPaths(paths);
                    Settings::onChanged(&oldWatcher,
                                        [&oldWatcher](const QString &) { oldWatcher.rebase(); });
                    const qint64 before = Settings::instance().writeCount();
                    QElapsedTimer timer;
                    timer.start();
                    for (int volume = 1; volume <= 100; ++volume) {
                        Settings::instance().setSounds(true, volume, QStringLiteral("音效一"));
                    }
                    oldUs = timer.nsecsElapsed() / 1000;
                    oldWrites = Settings::instance().writeCount() - before;
                    oldRebaseStamps = oldWatcher.lastRebaseStamps();
                    oldRebaseUs = oldWatcher.lastRebaseMicros();
                }

                // 改后：拖动只 preview，停手 commit 一次；自写回声只重算 settings.json。
                qint64 newUs = 0;
                qint64 newWrites = 0;
                int newRebaseStamps = 0;
                qint64 newRebaseUs = 0;
                {
                    Watcher newWatcher;
                    newWatcher.setPaths(paths);
                    Settings::onChanged(
                        &newWatcher,
                        [&newWatcher](const QString &path) { newWatcher.rebase(path); });
                    const qint64 before = Settings::instance().writeCount();
                    QElapsedTimer timer;
                    timer.start();
                    for (int volume = 1; volume <= 100; ++volume) {
                        Settings::instance().previewSounds(true, volume, QStringLiteral("音效一"));
                    }
                    Settings::instance().commitSounds();
                    newUs = timer.nsecsElapsed() / 1000;
                    newWrites = Settings::instance().writeCount() - before;
                    newRebaseStamps = newWatcher.lastRebaseStamps();
                    newRebaseUs = newWatcher.lastRebaseMicros();
                }

                lines << QStringLiteral(
                             "fixture=%1 goalsBytes=%2 dragSteps=100 oldWrites=%3 oldTotalUs=%4 "
                             "oldRebaseStamps=%5 oldRebaseUs=%6 newWrites=%7 newTotalUs=%8 "
                             "newRebaseStamps=%9 newRebaseUs=%10")
                             .arg(name)
                             .arg(goalsBytes)
                             .arg(oldWrites)
                             .arg(oldUs)
                             .arg(oldRebaseStamps)
                             .arg(oldRebaseUs)
                             .arg(newWrites)
                             .arg(newUs)
                             .arg(newRebaseStamps)
                             .arg(newRebaseUs);
                Settings::instance().discardPendingWrites();
            };

            runFixture(QStringLiteral("small"), 103 * 1024);
            runFixture(QStringLiteral("large"), 6912 * 1024); // ≈6.9 MB

            // 真控件上再走一遍：程序改 100 次 `valueChanged`（与拖动同一串信号），
            // 等 250ms 单次定时器落地，数这次到底写了几次、`settingsSaved` 发了几次。
            if (SettingsPage *page = window.findChild<SettingsPage *>()) {
                if (QSlider *slider =
                        page->findChild<QSlider *>(QStringLiteral("notificationVolumeSlider"))) {
                    Settings::instance().discardPendingWrites();
                    const qint64 before = Settings::instance().writeCount();
                    int savedSignals = 0;
                    const QMetaObject::Connection connection = QObject::connect(
                        page, &SettingsPage::settingsSaved, page,
                        [&savedSignals]() { ++savedSignals; });
                    QElapsedTimer timer;
                    timer.start();
                    for (int volume = 1; volume <= 100; ++volume) {
                        slider->setValue(volume);
                    }
                    QEventLoop loop; // 等那一次提交（250ms）落
                    QTimer::singleShot(400, &loop, &QEventLoop::quit);
                    loop.exec();
                    QObject::disconnect(connection);
                    lines << QStringLiteral(
                                 "uiNotificationDrag valueChanges=100 writes=%1 savedSignals=%2 "
                                 "totalUs=%3")
                                 .arg(Settings::instance().writeCount() - before)
                                 .arg(savedSignals)
                                 .arg(timer.nsecsElapsed() / 1000);
                }
                // 10 个白噪音滑杆各动 10 格（合计 100 个 valueChanged）：整份 states 只提交一次。
                QVector<QSlider *> noiseSliders;
                for (int i = 0; i < 10; ++i) {
                    if (QSlider *slider = page->findChild<QSlider *>(
                            QStringLiteral("noiseVolumeSlider%1").arg(i))) {
                        noiseSliders.append(slider);
                    }
                }
                if (noiseSliders.size() == 10) {
                    Settings::instance().discardPendingWrites();
                    const qint64 before = Settings::instance().writeCount();
                    int savedSignals = 0;
                    const QMetaObject::Connection connection = QObject::connect(
                        page, &SettingsPage::settingsSaved, page,
                        [&savedSignals]() { ++savedSignals; });
                    QElapsedTimer timer;
                    timer.start();
                    for (int step = 1; step <= 10; ++step) {
                        for (QSlider *slider : noiseSliders) {
                            slider->setValue(step * 10);
                        }
                    }
                    QEventLoop loop;
                    QTimer::singleShot(400, &loop, &QEventLoop::quit);
                    loop.exec();
                    QObject::disconnect(connection);
                    lines << QStringLiteral(
                                 "uiNoiseDrag valueChanges=100 writes=%1 savedSignals=%2 "
                                 "totalUs=%3")
                                 .arg(Settings::instance().writeCount() - before)
                                 .arg(savedSignals)
                                 .arg(timer.nsecsElapsed() / 1000);
                }
            }
        }
        writeProbeReport(report, lines);
        return 0; // 探针自己走完就退出（不建事件循环）
    }

    return -1;
}

} // namespace probes
} // namespace jiwei
