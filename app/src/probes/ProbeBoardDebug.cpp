#include "probes/ProbeBoardDebug.h"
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

namespace jiwei
{
namespace probes
{

int runBoardDebugProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;

    // --debug-analysis-board <报告> [png]：Phase 6 的压力板探针。
    // 500 。/ 1000 线，量平。缩放、可见缩略图、几何与右栏状态；会写盘，配隔。APPDATA。
    const int analysisBoardArg = int(probeArgs.indexOf(QStringLiteral("--debug-analysis-board")));
    if (analysisBoardArg >= 0 && analysisBoardArg + 1 < args.size()) {
        const QString report = QFileInfo(args.at(analysisBoardArg + 1)).absoluteFilePath();
        QString png;
        if (analysisBoardArg + 2 < args.size()
            && !args.at(analysisBoardArg + 2).startsWith(QLatin1Char('-'))) {
            png = QFileInfo(args.at(analysisBoardArg + 2)).absoluteFilePath();
        }
        QString goalId;
        for (const jiwei::GoalRow &row : context->goals->snapshot().flattenRows()) {
            if (row.id != jiwei::GLOBAL_GOAL_ID) {
                goalId = row.id;
                break;
            }
        }
        if (goalId.isEmpty()) {
            goalId = QString::fromLatin1(jiwei::GLOBAL_GOAL_ID);
        }
        jiwei::BoardStore store(context->dataPath);
        const jiwei::BoardLoadResult loaded = store.load(goalId);
        if (loaded.ok && !loaded.found) {
            jiwei::BoardDocument document = jiwei::makeBlankBoard(goalId);
            store.save(document);
        }
        if (loaded.ok) {
            auto *board = new jiwei::BoardWindow(*context, goalId,
                                                 context->goals->title(goalId));
            board->show();
            QTimer::singleShot(1200, board, [board, report, png]() {
                board->debugRunAnalysisProbe(report, png);
                QCoreApplication::exit(0);
            });
            return QApplication::exec();
        }
    }

    // --debug-board-media <报告> [png]：票 07 的 A 场景（20 张视频卡的分析板）。
    // 可选 `--board-media-case a|c1|c2|d|e`（默认 a；C/D/E 是两窗 / 切目录 / 删源撤销），
    // `--board-media-other-data <目录>` 给 D 用。会写板文件与截图，务必配隔离的 APPDATA。
    const int boardMediaArg = int(probeArgs.indexOf(QStringLiteral("--debug-board-media")));
    if (boardMediaArg >= 0 && boardMediaArg + 1 < args.size()) {
        const QString report = QFileInfo(args.at(boardMediaArg + 1)).absoluteFilePath();
        QString png;
        if (boardMediaArg + 2 < args.size()
            && !args.at(boardMediaArg + 2).startsWith(QLatin1Char('-'))) {
            png = QFileInfo(args.at(boardMediaArg + 2)).absoluteFilePath();
        }
        QString mediaCase = QStringLiteral("a");
        const int caseArg = int(probeArgs.indexOf(QStringLiteral("--board-media-case")));
        if (caseArg >= 0 && caseArg + 1 < args.size()) {
            mediaCase = args.at(caseArg + 1).toLower();
        }
        QString otherData;
        const int otherArg = int(probeArgs.indexOf(QStringLiteral("--board-media-other-data")));
        if (otherArg >= 0 && otherArg + 1 < args.size()) {
            otherData = args.at(otherArg + 1);
        }
        QString goalId;
        const int mediaGoalArg = int(probeArgs.indexOf(QStringLiteral("--board-media-goal")));
        if (mediaGoalArg >= 0 && mediaGoalArg + 1 < args.size()) {
            goalId = args.at(mediaGoalArg + 1);
        }
        if (goalId.isEmpty()) {
            for (const jiwei::GoalRow &row : context->goals->snapshot().flattenRows()) {
                if (row.id != jiwei::GLOBAL_GOAL_ID) {
                    goalId = row.id;
                    break;
                }
            }
        }
        if (goalId.isEmpty()) {
            goalId = QString::fromLatin1(jiwei::GLOBAL_GOAL_ID);
        }
        jiwei::BoardStore store(context->dataPath);
        jiwei::BoardLoadResult loaded = store.load(goalId);
        if (loaded.ok && !loaded.found) {
            jiwei::BoardDocument document = jiwei::makeBlankBoard(goalId);
            store.save(document);
            loaded = store.load(goalId);
        }
        if (!loaded.ok) {
            jiwei::writeProbeReport(report, {QStringLiteral("error=%1").arg(loaded.error)});
            QCoreApplication::exit(0);
            return QApplication::exec();
        }
        // 先把主窗口的那一帧画完再取基线：`show()` 之后、事件循环之前量到的 private
        // 还没有任何页面/绘制资源（本机 22MB），拿它当"空窗口"会让阈值失真。
        {
            QEventLoop settle;
            QTimer::singleShot(500, &settle, &QEventLoop::quit);
            settle.exec();
        }
        const auto baseline = jiwei::probes::processMemorySnapshot();
        auto *board = new jiwei::BoardWindow(*context, goalId, context->goals->title(goalId));
        auto *openTimer = new QElapsedTimer;
        openTimer->start();
        board->show();
        board->raise();
        board->activateWindow();

        const auto firstVideoPath = [&loaded, context]() {
            for (const jiwei::BoardCard &card : loaded.document.cards) {
                if (card.kind == jiwei::BoardCardKind::Attachment
                    && card.sourceKind == jiwei::AttachmentKind::kVideo
                    && !card.sourcePath.isEmpty()) {
                    return jiwei::attachment_store::attachmentFullPath(context->dataPath,
                                                                      card.sourcePath);
                }
            }
            return QString();
        }();

        if (mediaCase == QStringLiteral("a")) {
            // 票 13：`--board-media-no-play` 只跑缩略图（开板 → 100% → 逐卡 → 关板），
            // 给"纯缩略图浏览 ≤ +60 / 没播放过的进程关板后 ≤ +15"两拍一个干净的参照。
            if (QApplication::arguments().contains(QStringLiteral("--board-media-no-play"))) {
                board->debugSkipPlaybackForMediaProbe();
            }
            QTimer::singleShot(50, qApp, [board, report, png, openTimer, baseline]() {
                board->debugRunBoardMediaProbe(report, png, openTimer->elapsed(),
                                               baseline.privateBytes,
                                               baseline.workingSetBytes);                // 板窗已经 close()（删除排在队列里）：等事件循环把它与抽帧线程收完，
                // 再补写 `afterClose` 那一拍。这里不碰已经要销毁的板窗。
                QTimer::singleShot(1500, qApp, [report]() {
                    // 板窗析构会继续把子项排进 DeferredDelete：只冲一遍等于只拆了最外层，
                    // 量到的"关板后"还挂着场景/卡片的堆。冲到没有新排队为止（上限 5 轮）。
                    for (int i = 0; i < 5; ++i) {
                        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                    }
                    const auto memory = jiwei::probes::processMemorySnapshot();
                    QFile out(report);
                    if (out.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
                        out.write(QStringLiteral("phase=afterClose %1 qtDecodes=%2\n")
                                      .arg(jiwei::probes::processMemoryFields(memory)
                                               .join(QLatin1Char(' ')))
                                      .arg(jiwei::video_thumbs::qtDecoderCallCount())
                                      .toUtf8());
                    }
                    QCoreApplication::exit(0);
                });
            });
            return QApplication::exec();
        }

        // C/D/E 共用：一份逐拍记录。定时器一律挂在 qApp 上——板窗/时间线窗会在中途
        // 关掉（WA_DeleteOnClose），挂在它们身上的定时器会被一起取消，收尾那一拍就没了。
        auto *lines = new QStringList;
        const auto record = [lines](const QString &tag, const QString &state) {
            lines->append(QStringLiteral("%1 %2").arg(tag, state));
        };
        const auto finish = [lines, report](qint64 atMs) {
            lines->append(QStringLiteral("elapsedMs=%1").arg(atMs));
            jiwei::writeProbeReport(report, *lines);
            QCoreApplication::exit(0);
        };
        const auto flush = [lines, report]() { jiwei::writeProbeReport(report, *lines); };
        const auto stateNow = [context]() {
            const auto *playback = context->playback;
            const auto memory = jiwei::probes::processMemorySnapshot();
            return QStringLiteral("playing=%1 modelState=%2 sourceCleared=%3 currentId=%4 "
                                  "privateMB=%5 wsMB=%6")
                .arg(playback != nullptr
                             && playback->state() == jiwei::media_playback::MediaPlaybackState::Playing
                         ? 1
                         : 0)
                .arg(playback != nullptr
                         ? QLatin1String(jiwei::media_playback::stateName(playback->state()))
                         : QLatin1String("noBackend"))
                .arg(playback != nullptr && playback->sourceCleared() ? 1 : 0)
                .arg(playback == nullptr || playback->currentId().isEmpty()
                         ? QStringLiteral("<none>")
                         : playback->currentId())
                .arg(double(memory.privateBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                .arg(double(memory.workingSetBytes) / (1024.0 * 1024.0), 0, 'f', 1);
        };

        if (mediaCase == QStringLiteral("c1") || mediaCase == QStringLiteral("c2")) {
            auto *timeline = new jiwei::TimelineWindow(*context, goalId,
                                                       context->goals->title(goalId));
            timeline->setAttribute(Qt::WA_DeleteOnClose, true);
            timeline->show();
            QPointer<jiwei::BoardWindow> boardGuard(board);
            QPointer<jiwei::TimelineWindow> timelineGuard(timeline);
            QElapsedTimer clock;
            clock.start();
            if (mediaCase == QStringLiteral("c1")) {
                QTimer::singleShot(600, qApp, [board]() { board->debugPlayFirstVideo(); });
                QTimer::singleShot(1800, qApp, [record, stateNow, boardGuard]() {
                    if (!boardGuard) {
                        return;
                    }
                    record(QStringLiteral("afterPlay"),
                           stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields());
                });
                QTimer::singleShot(2100, qApp, [record, stateNow, timelineGuard]() {
                    if (timelineGuard) {
                        timelineGuard->close();
                    }
                    record(QStringLiteral("afterCloseTimeline"), stateNow());
                });
                QTimer::singleShot(2500, qApp, [record, stateNow, boardGuard]() {
                    if (!boardGuard) {
                        return;
                    }
                    record(QStringLiteral("afterTimelineGone"),
                           stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields());
                });
                QTimer::singleShot(2800, qApp, [record, stateNow, boardGuard, flush]() {
                    if (!boardGuard) {
                        return;
                    }
                    record(QStringLiteral("beforeCloseBoard"), stateNow());
                    // `closeEvent` 的第一步就是 owner 停播；先走同一判定并把状态写盘——
                    // 关窗本身在"抽帧线程已启动"时会卡在析构里（见 A），不能等它。
                    boardGuard->debugStopPlaybackIfOwner();
                    record(QStringLiteral("afterOwnerStop"), stateNow());
                    flush();
                    ::PostMessageW(reinterpret_cast<HWND>(boardGuard->winId()), WM_CLOSE, 0, 0);
                });
                QTimer::singleShot(3600, qApp, [record, stateNow, finish, clock]() {
                    record(QStringLiteral("afterCloseBoard"), stateNow());
                    finish(clock.elapsed());
                });
            } else {
                auto *playerGuard = new QPointer<jiwei::VideoPlayerWindow>();
                QTimer::singleShot(600, qApp, [timeline, firstVideoPath, context, playerGuard]() {
                    if (!firstVideoPath.isEmpty() && timeline != nullptr) {
                        auto *player = new jiwei::VideoPlayerWindow(firstVideoPath, timeline,
                                                                    context->playback);
                        player->setAttribute(Qt::WA_DeleteOnClose, true);
                        *playerGuard = player;
                        player->show();
                    }
                });
                QTimer::singleShot(1700, qApp, [record, stateNow]() {
                    record(QStringLiteral("afterTimelinePlay"), stateNow());
                });
                QTimer::singleShot(2000, qApp, [record, stateNow, boardGuard]() {
                    if (boardGuard) {
                        ::PostMessageW(reinterpret_cast<HWND>(boardGuard->winId()), WM_CLOSE, 0, 0);
                    }
                    record(QStringLiteral("afterCloseBoard"), stateNow());
                });
                QTimer::singleShot(2500, qApp, [record, stateNow, timelineGuard, playerGuard,
                                               finish, flush, clock]() {
                    record(QStringLiteral("beforeCloseTimeline"), stateNow());
                    flush(); // 卡在时间线/播放窗销毁里时，报告至少留到这一拍
                    if (timelineGuard) {
                        ::PostMessageW(reinterpret_cast<HWND>(timelineGuard->winId()), WM_CLOSE,
                                       0, 0);
                    }
                    // 时间线只是播放窗的**打开来源**，不是父窗：关时间线后播放窗和播放
                    // 都应继续（playerAlive=1）。只有手动关播放窗才停——下面补这一步，
                    // 两条出口都在同一份报告里钉住。
                    QElapsedTimer poll;
                    poll.start();
                    while (poll.elapsed() < 600) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                        QThread::msleep(2);
                    }
                    record(QStringLiteral("afterCloseTimeline"),
                           stateNow() + QStringLiteral(" playerAlive=%1")
                                            .arg(playerGuard->isNull() ? 0 : 1));
                    if (!playerGuard->isNull()) {
                        playerGuard->data()->close();
                    }
                    poll.restart();
                    while (!playerGuard->isNull() && poll.elapsed() < 2000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                        QThread::msleep(2);
                    }
                    record(QStringLiteral("afterClosePlayer"),
                           stateNow() + QStringLiteral(" playerAlive=%1")
                                            .arg(playerGuard->isNull() ? 0 : 1));
                    finish(clock.elapsed());
                });
            }
            return QApplication::exec();
        }

        if (mediaCase == QStringLiteral("d")) {
            QElapsedTimer clock;
            clock.start();
            QTimer::singleShot(600, qApp, [board]() { board->debugPlayFirstVideo(); });
            QTimer::singleShot(1600, qApp, [record, stateNow, boardGuard = QPointer<jiwei::BoardWindow>(board)]() {
                if (!boardGuard) {
                    return;
                }
                record(QStringLiteral("beforeSwitch"),
                       stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields());
            });
            QTimer::singleShot(1800, qApp, [board, otherData]() {
                if (!otherData.isEmpty()) {
                    board->debugSwitchDataPath(otherData);
                }
            });
            QTimer::singleShot(2500, qApp, [record, stateNow, boardGuard = QPointer<jiwei::BoardWindow>(board)]() {
                if (!boardGuard) {
                    return;
                }
                record(QStringLiteral("afterSwitch"),
                       stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields());
            });
            QTimer::singleShot(2900, qApp, [record, stateNow, finish, clock]() {
                record(QStringLiteral("final"), stateNow());
                finish(clock.elapsed());
            });
            return QApplication::exec();
        }

        if (mediaCase == QStringLiteral("e")) {
            QElapsedTimer clock;
            clock.start();
            QPointer<jiwei::BoardWindow> boardGuard(board);
            QTimer::singleShot(600, qApp, [board]() { board->debugPlayFirstVideo(); });
            QTimer::singleShot(1600, qApp, [record, stateNow, boardGuard]() {
                if (!boardGuard) {
                    return;
                }
                record(QStringLiteral("beforeDelete"),
                       stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields());
            });
            QTimer::singleShot(1800, qApp, [boardGuard]() {
                if (boardGuard) {
                    boardGuard->debugDeletePlayingCard();
                }
            });
            QTimer::singleShot(2300, qApp, [record, stateNow, boardGuard]() {
                if (!boardGuard) {
                    return;
                }
                record(QStringLiteral("afterDelete"),
                       stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields()
                           + QStringLiteral(" cards=%1").arg(boardGuard->debugCardCount()));
            });
            QTimer::singleShot(2500, qApp, [boardGuard]() {
                if (boardGuard) {
                    boardGuard->debugUndo();
                }
            });
            QTimer::singleShot(3100, qApp, [record, stateNow, boardGuard]() {
                if (!boardGuard) {
                    return;
                }
                record(QStringLiteral("afterUndo"),
                       stateNow() + QLatin1Char(' ') + boardGuard->debugVideoOverlayFields()
                           + QStringLiteral(" cards=%1").arg(boardGuard->debugCardCount()));
            });
            QTimer::singleShot(3500, qApp, [record, stateNow, finish, clock]() {
                record(QStringLiteral("final"), stateNow());
                finish(clock.elapsed());
            });
            return QApplication::exec();
        }

        jiwei::writeProbeReport(report, {QStringLiteral("error=unknown --board-media-case %1").arg(mediaCase)});
        QCoreApplication::exit(0);
        return QApplication::exec();
    }

    //
    // 复现“关闭分析板后程序卡、再次打开也卡/打不开”：走 GoalsPage::onOpenBoard 的
    // 同一个注册表（不是直接 new BoardWindow），第二次打开必须是新的板窗。
    const int boardReopenArg = int(probeArgs.indexOf(QStringLiteral("--debug-board-reopen")));
    if (boardReopenArg >= 0 && boardReopenArg + 1 < args.size()) {
        const QString report = QFileInfo(args.at(boardReopenArg + 1)).absoluteFilePath();
        QString goalId = (boardReopenArg + 2 < args.size()
                          && !args.at(boardReopenArg + 2).startsWith(QLatin1Char('-')))
                             ? args.at(boardReopenArg + 2)
                             : QString();
        if (goalId.isEmpty()) {
            for (const jiwei::GoalRow &row : context->goals->snapshot().flattenRows()) {
                if (row.id != jiwei::GLOBAL_GOAL_ID) {
                    goalId = row.id;
                    break;
                }
            }
        }
        // 与 `--debug-board-media` / `--show board` 同一条回落：没有非全局目标时用
        // 全局目标，**不要**把空 id 交给 `onOpenBoard`。空 id 既不是用户能走到的路径
        //（目标页总带真实 id），也会去读 `boards/.json`、弹出模板选择，探针测到的就
        // 不是夹具里那块板了（票 14 的 0xC0000374 正是从这里暴露出来的）。
        if (goalId.isEmpty()) {
            goalId = QString::fromLatin1(jiwei::GLOBAL_GOAL_ID);
        }
        auto *goalsPage = window.findChild<jiwei::GoalsPage *>();
        auto *lines = new QStringList;
        const auto boardNow = []() -> jiwei::BoardWindow * {
            for (QWidget *top : QApplication::topLevelWidgets()) {
                if (auto *board = qobject_cast<jiwei::BoardWindow *>(top);
                    board != nullptr && board->isVisible()) {
                    return board;
                }
            }
            return nullptr;
        };
        QTimer::singleShot(600, goalsPage, [goalsPage, goalId]() {
            QMetaObject::invokeMethod(goalsPage, "onOpenBoard", Q_ARG(QString, goalId));
        });
        QTimer::singleShot(950, goalsPage, [lines, boardNow]() {
            jiwei::BoardWindow *board = boardNow();
            lines->append(QStringLiteral("firstOpen=%1").arg(board != nullptr ? 1 : 0));
            if (board != nullptr) {
                board->close();
                lines->append(QStringLiteral("firstCloseCalled=1"));
            }
        });
        QTimer::singleShot(1100, goalsPage, [goalsPage, goalId, lines]() {
            lines->append(QStringLiteral("secondOpenCalled=1"));
            QMetaObject::invokeMethod(goalsPage, "onOpenBoard", Q_ARG(QString, goalId));
        });
        QTimer::singleShot(1500, goalsPage, [lines, boardNow]() {
            jiwei::BoardWindow *board = boardNow();
            lines->append(QStringLiteral("secondOpen=%1").arg(board != nullptr ? 1 : 0));
            if (board != nullptr) {
                board->close();
                lines->append(QStringLiteral("secondCloseCalled=1"));
            }
        });
        QTimer::singleShot(1650, goalsPage, [goalsPage, goalId, lines]() {
            lines->append(QStringLiteral("thirdOpenCalled=1"));
            QMetaObject::invokeMethod(goalsPage, "onOpenBoard", Q_ARG(QString, goalId));
        });
        QTimer::singleShot(2800, goalsPage, [boardNow, lines, report]() {
            jiwei::BoardWindow *board = boardNow();
            lines->append(QStringLiteral("thirdOpen=%1").arg(board != nullptr ? 1 : 0));
            QFile out(report);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                out.write(lines->join(QLatin1Char('\n')).toUtf8());
                out.write("\n");
            }
            QCoreApplication::exit(0);
        });
        return QApplication::exec();
    }
    return -1;
}

} // namespace probes
} // namespace jiwei
