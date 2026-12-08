#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowBoard(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    QWidget *&shown = state.shown;
        if (args.at(showArg + 1) == QStringLiteral("board")) {
            // --show board [goalId]：分析板（Phase 2 截图核对）。
            // **会写 <dataPath>/boards/<goalId>.json**：请配隔离的 APPDATA 跑。
            QString goalId = (showArg + 2 < args.size()
                              && !args.at(showArg + 2).startsWith(QLatin1Char('-')))
                                 ? args.at(showArg + 2)
                                 : QString();
            if (goalId.isEmpty()) {
                for (const jiwei::GoalRow &row : context->goals->snapshot().flattenRows()) {
                    if (row.id != jiwei::GLOBAL_GOAL_ID) {
                        goalId = row.id;
                        break;
                    }
                }
            }
            if (!goalId.isEmpty()) {
                jiwei::BoardStore store(context->dataPath);
                const jiwei::BoardLoadResult loaded = store.load(goalId);
                if (loaded.ok && !loaded.found) {
                    jiwei::BoardDocument document = jiwei::makeRetroTemplate(goalId);
                    store.save(document);
                }
                if (loaded.ok) {
                    auto *board = new jiwei::BoardWindow(*context, goalId,
                                                         context->goals->title(goalId));
                    const int noteArg = int(probeArgs.indexOf(QStringLiteral("--board-add-note")));
                    if (noteArg >= 0 && noteArg + 1 < args.size()) {
                        const QString text = args.at(noteArg + 1);
                        QTimer::singleShot(700, board, [board, text]() {
                            board->debugCreateNote(text, QPointF(120, 800));
                        });
                    }
                    if (probeArgs.has(QStringLiteral("--board-edit-note"))) {
                        QTimer::singleShot(900, board, [board]() {
                            board->debugEditFirstNote();
                        });
                    }
                    const int setNoteArg = int(probeArgs.indexOf(QStringLiteral("--board-set-note")));
                    if (setNoteArg >= 0 && setNoteArg + 1 < args.size()) {
                        const QString text = args.at(setNoteArg + 1);
                        QTimer::singleShot(1500, board, [board, text]() {
                            board->debugCommitFirstNote(text);
                        });
                    }
                    // --board-add-sources：把第一条时间线记录、第一个附件、第一个子目标
                    // 走与来源栏双击同一条路径加到固定位置（截图核对引用卡）。
                    if (probeArgs.has(QStringLiteral("--board-add-sources"))) {
                        QTimer::singleShot(1000, board, [board]() {
                            board->debugAddFirstSources();
                        });
                    }
                    // --board-play-video：播放板上第一张视频卡（票 05 的截图核对；完整
                    // `--debug-board-media` 是 07）。
                    if (probeArgs.has(QStringLiteral("--board-play-video"))) {
                        QTimer::singleShot(1500, board, [board]() {
                            board->debugPlayFirstVideo();
                        });
                    }
                    if (probeArgs.has(QStringLiteral("--board-play-voice"))) {
                        QTimer::singleShot(1500, board, [board]() {
                            board->debugPlayFirstVoice();
                        });
                    }
                    {
                        const int hoverArg =
                            int(probeArgs.indexOf(QStringLiteral("--board-hover-video")));
                        if (hoverArg >= 0) {
                            qint64 positionMs = 2000;
                            if (hoverArg + 1 < args.size()
                                && !args.at(hoverArg + 1).startsWith(QLatin1Char('-'))) {
                                positionMs = args.at(hoverArg + 1).toLongLong();
                            }
                            QTimer::singleShot(3200, board, [board, positionMs]() {
                                board->debugHoverFirstVideoProgress(positionMs);
                            });
                        }
                    }
                    {
                        const int switchArg =
                            int(probeArgs.indexOf(QStringLiteral("--board-switch-video")));
                        if (switchArg >= 0) {
                            QString report;
                            if (switchArg + 1 < args.size()
                                && !args.at(switchArg + 1).startsWith(QLatin1Char('-'))) {
                                report = args.at(switchArg + 1);
                            }
                            QTimer::singleShot(1400, board, [board, report]() {
                                board->debugSwitchFirstTwoVideos(report);
                            });
                        }
                    }
                    if (probeArgs.has(QStringLiteral("--board-zoom-100"))) {
                        QTimer::singleShot(1000, board, [board]() { board->debugZoomTo100(); });
                    }
                    {
                        const int voiceProbeArg =
                            int(probeArgs.indexOf(QStringLiteral("--debug-board-voice")));
                        if (voiceProbeArg >= 0 && voiceProbeArg + 1 < args.size()) {
                            const QString report = args.at(voiceProbeArg + 1);
                            QString png;
                            if (voiceProbeArg + 2 < args.size()
                                && !args.at(voiceProbeArg + 2).startsWith(QLatin1Char('-'))) {
                                png = args.at(voiceProbeArg + 2);
                            }
                            QTimer::singleShot(
                                1600, board, [board, report, png]() {
                                    board->debugRunBoardVoiceProbe(report, png);
                                });
                        }
                    }
                    {
                        const int videoClickArg =
                            int(probeArgs.indexOf(QStringLiteral("--debug-board-video-clicks")));
                        if (videoClickArg >= 0 && videoClickArg + 2 < args.size()) {
                            const QString report = args.at(videoClickArg + 1);
                            const int clicks = args.at(videoClickArg + 2).toInt();
                            QTimer::singleShot(1600, board, [board, report, clicks]() {
                                board->debugRunBoardVideoClickProbe(report, clicks);
                            });
                        }
                    }
                    {
                        const int videoPerfArg =
                            int(probeArgs.indexOf(QStringLiteral("--debug-board-video-perf")));
                        if (videoPerfArg >= 0 && videoPerfArg + 1 < args.size()) {
                            const QString report = args.at(videoPerfArg + 1);
                            QTimer::singleShot(1600, board, [board, report]() {
                                board->debugRunBoardVideoPerfProbe(report);
                            });
                        }
                    }
                    // --board-phase4：铺一组角色卡 + 四种连线（截图核对连。右栏/低缩放）。
                    if (probeArgs.has(QStringLiteral("--board-phase4"))) {
                        QTimer::singleShot(1050, board, [board]() {
                            board->debugBuildPhase4();
                        });
                    }
                    // --board-select-frame：选中第一个区域（截图核对区域属性里的颜色行）。
                    if (probeArgs.has(QStringLiteral("--board-select-frame"))) {
                        QTimer::singleShot(1350, board, [board]() {
                            board->debugSelectFirstFrame();
                        });
                    }
                    // --board-expand-group <0..4>：展开右栏的一个类型分组（截图核对分组行）。
                    const int expandGroupArg =
                        int(probeArgs.indexOf(QStringLiteral("--board-expand-group")));
                    if (expandGroupArg >= 0 && expandGroupArg + 1 < args.size()) {
                        const int role = args.at(expandGroupArg + 1).toInt();
                        QTimer::singleShot(1500, board, [board, role]() {
                            board->debugExpandInspectorGroup(role);
                        });
                    }
                    const int boardSearchArg =
                        int(probeArgs.indexOf(QStringLiteral("--board-search")));
                    if (boardSearchArg >= 0 && boardSearchArg + 1 < args.size()) {
                        const QString text = args.at(boardSearchArg + 1);
                        QTimer::singleShot(1150, board, [board, text]() {
                            board->debugSetSearch(text);
                        });
                    }
                    if (probeArgs.has(QStringLiteral("--board-focus"))) {
                        QTimer::singleShot(1200, board, [board]() {
                            board->debugSetFocusOnly(true);
                        });
                    }
                    if (probeArgs.has(QStringLiteral("--board-writeback"))) {
                        QTimer::singleShot(1400, board, [board]() {
                            board->debugWriteBackFirstOutcomes();
                        });
                    }
                    const int switchBoardArg =
                        int(probeArgs.indexOf(QStringLiteral("--board-switch-data-path")));
                    if (switchBoardArg >= 0 && switchBoardArg + 1 < args.size()) {
                        const QString path = args.at(switchBoardArg + 1);
                        QTimer::singleShot(1800, board, [board, path]() {
                            board->debugSwitchDataPath(path);
                        });
                    }
                    // --board-source-tab <0|1|2>：切来源栏三 tab 截图。
                    const int sourceTabArg =
                        int(probeArgs.indexOf(QStringLiteral("--board-source-tab")));
                    if (sourceTabArg >= 0 && sourceTabArg + 1 < args.size()) {
                        const int tab = args.at(sourceTabArg + 1).toInt();
                        QTimer::singleShot(1100, board, [board, tab]() {
                            board->debugSelectSourceTab(tab);
                        });
                    }
                    // --board-flash <报告>：连拍板窗上屏头几帧（白。暗色标题栏回归）。
                    // 必须。`show()` 之前启动，且优先。`--grab-page` 的收尾定时器。
                    const int boardFlashArg =
                        int(probeArgs.indexOf(QStringLiteral("--board-flash")));
                    if (boardFlashArg >= 0 && boardFlashArg + 1 < args.size()) {
                        screen::startFlashBurst(args.at(boardFlashArg + 1), 60);
                    }
                    shown = board;
                }
            }
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
