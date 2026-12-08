#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowTimeline(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    QWidget *&shown = state.shown;
        if (args.at(showArg + 1) == QStringLiteral("timeline")) {
            auto *timeline = new jiwei::TimelineWindow(*context, QStringLiteral("global-goal"),
                                                       QStringLiteral("全局目标"));
            shown = timeline;
            // --timeline-add：展开"添加"面板（截图核对用，点 ＋ 之后的形态）
            if (probeArgs.has(QStringLiteral("--timeline-add"))) {
                QTimer::singleShot(600, timeline, [timeline]() { jiwei::probes::forWindow(*timeline).debugOpenInputPanel(); });
            }
            // --timeline-image：往添加面板塞一张占位图（核对图片预览版式）。
            // --timeline-images <n>：一次塞 n 张（核对**换行**——一行放得下几个）
            // 换行之后会不会被裁掉，只有真塞几张才看得出来。
            const int timelineImagesArg = int(probeArgs.indexOf(QStringLiteral("--timeline-images")));
            if (timelineImagesArg >= 0 && timelineImagesArg + 1 < args.size()) {
                const int count = args.at(timelineImagesArg + 1).toInt();
                QTimer::singleShot(800, timeline, [timeline, count]() {
                    jiwei::probes::forWindow(*timeline).debugAddPendingImage(count);
                });
            } else if (probeArgs.has(QStringLiteral("--timeline-image"))) {
                QTimer::singleShot(800, timeline, [timeline]() { jiwei::probes::forWindow(*timeline).debugAddPendingImage(); });
            }
            // --timeline-video <视频路径>：往添加面板塞一个视频（走与"挑视频"同一条后半段：
            // 归类 → 抽帧 → 待存列表 → 预览），核对缩略图与时长角标
            const int timelineVideoArg = int(probeArgs.indexOf(QStringLiteral("--timeline-video")));
            if (timelineVideoArg >= 0 && timelineVideoArg + 1 < args.size()) {
                const QString videoPath = args.at(timelineVideoArg + 1);
                QTimer::singleShot(800, timeline,
                                   [timeline, videoPath]() { jiwei::probes::forWindow(*timeline).debugAddPendingVideo(videoPath); });
            }
            // --timeline-file <文件路径>：往添加面板塞一个"其它文件"（票 06），走的是与
            // `--timeline-video` 同一条后半段（归类 → 待存列表 → 预览的文件行）
            const int timelineFileArg = int(probeArgs.indexOf(QStringLiteral("--timeline-file")));
            if (timelineFileArg >= 0 && timelineFileArg + 1 < args.size()) {
                const QString attachmentPath = args.at(timelineFileArg + 1);
                QTimer::singleShot(800, timeline, [timeline, attachmentPath]() {
                    jiwei::probes::forWindow(*timeline).debugAddPendingFile(attachmentPath);
                });
            }
            // --timeline-edit：进入第一条记录的行内编辑态（截图核对编辑卡片真的画出来）
            if (probeArgs.has(QStringLiteral("--timeline-edit"))) {
                QTimer::singleShot(600, timeline, [timeline]() { jiwei::probes::forWindow(*timeline).debugStartEdit(); });
            }
            // --timeline-filter-index <i>：把类型筛选切到第 i 档后截图，用来逐档核对选中色。
            // 比 --debug-timeline-filter 直接：那条是"按定时器走 150 步"的时序探针，
            // 只会把中间过程写进报告，抓不到"某一档选中时长什么样"。
            const int filterIndexArg = int(probeArgs.indexOf(QStringLiteral("--timeline-filter-index")));
            if (filterIndexArg >= 0 && filterIndexArg + 1 < args.size()) {
                const int index = args.at(filterIndexArg + 1).toInt();
                QTimer::singleShot(500, timeline,
                                   [timeline, index]() { jiwei::probes::forWindow(*timeline).debugSelectFilter(index); });
            }
            // --debug-reset-probe <file>：点"重置"并连拍，排查"一闪而过的小窗"
            const int resetProbeArg = int(probeArgs.indexOf(QStringLiteral("--debug-reset-probe")));
            if (resetProbeArg >= 0 && resetProbeArg + 1 < args.size()) {
                const QString probeFile = args.at(resetProbeArg + 1);
                QTimer::singleShot(1500, timeline,
                                   [timeline, probeFile]() { jiwei::probes::forWindow(*timeline).debugResetProbe(probeFile); });
            }
            // --calendar-shot <png> <txt>：展开月历并截图 + 几何文本（核对弹窗版式）
            // 可选第三个参数 --calendar-month yyyy-MM 指定月份（核对 6 行月份）
            const int calendarArg = int(probeArgs.indexOf(QStringLiteral("--calendar-shot")));
            if (calendarArg >= 0 && calendarArg + 2 < args.size()) {
                const QString pngFile = args.at(calendarArg + 1);
                const QString textFile = args.at(calendarArg + 2);
                QDate month;
                const int monthArg = int(probeArgs.indexOf(QStringLiteral("--calendar-month")));
                if (monthArg >= 0 && monthArg + 1 < args.size()) {
                    month = QDate::fromString(args.at(monthArg + 1) + QStringLiteral("-01"),
                                              QStringLiteral("yyyy-MM-dd"));
                }
                QTimer::singleShot(1500, timeline, [timeline, pngFile, textFile, month]() {
                    jiwei::probes::forWindow(*timeline).debugDumpCalendar(pngFile, textFile, month);
                });
            }
            // --timeline-date <yyyy-MM-dd>：预设起始日期（截图核对"选完日期后的显示"）
            const int timelineDateArg = int(probeArgs.indexOf(QStringLiteral("--timeline-date")));
            if (timelineDateArg >= 0 && timelineDateArg + 1 < args.size()) {
                const QDate date = QDate::fromString(args.at(timelineDateArg + 1), QStringLiteral("yyyy-MM-dd"));
                if (date.isValid()) {
                    QTimer::singleShot(600, timeline,
                                       [timeline, date]() { jiwei::probes::forWindow(*timeline).debugSetStartDate(date); });
                }
            }
            // --debug-timeline-grow <行数> <file>：展开添加面板并往输入框灌 n 行，
            // 核对"输入框随内容长高 + 外层滚动条跟着光标走"（与添加目标窗同一个缺陷）
            const int timelineGrowArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-grow")));
            if (timelineGrowArg >= 0 && timelineGrowArg + 2 < args.size()) {
                const int lineCount = args.at(timelineGrowArg + 1).toInt();
                const QString growFile = args.at(timelineGrowArg + 2);
                QTimer::singleShot(1500, timeline, [timeline, lineCount, growFile]() {
                    jiwei::probes::forWindow(*timeline).debugGrowInput(lineCount, growFile);
                    QCoreApplication::exit(0);
                });
            }
            // --debug-timeline-kind-tabs <file>：依次点五档筛选，报告每档筛出的行分类。
            // 与上面那条的分工见头文件：一条量性能、一条量"分类对不对"。
            const int kindTabsArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-kind-tabs")));
            if (kindTabsArg >= 0 && kindTabsArg + 1 < args.size()) {
                const QString report = args.at(kindTabsArg + 1);
                QTimer::singleShot(900, timeline,
                                   [timeline, report]() { jiwei::probes::forWindow(*timeline).debugDumpKindTabs(report); });
                return QApplication::exec();
            }
            // --debug-timeline-filter <file>：依次点一遍五档类型筛选（全部/记录/思考/决策/系统），
            // 记录每次切换过程中"布局最空的时候有几行"与"新建了几行"。
            const int timelineFilterArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-filter")));
            if (timelineFilterArg >= 0 && timelineFilterArg + 1 < args.size()) {
                const QString report = args.at(timelineFilterArg + 1);
                // **不要在这里 quit**：这条探针自己用定时器逐步点按钮（每步要让事件循环
                // 跑一拍，绘制才会发生），跑完由它自己退出。
                QTimer::singleShot(1200, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugFilterProbe(report);
                });
                return QApplication::exec();
            }
            // --debug-timeline-order <file>：点一次排序按钮，再把"期望顺序 vs 控件顺序"写出来。
            // 用来复现"点了排序但第一项没变"这类问题（肉眼分不清是数据没排还是控件没重挂）。
            const int timelineOrderArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-order")));
            if (timelineOrderArg >= 0 && timelineOrderArg + 1 < args.size()) {
                const QString report = args.at(timelineOrderArg + 1);
                QTimer::singleShot(1200, timeline, [timeline, report]() {
                    // 点击前后各写一份：`.before.txt` 与最终报。
                    jiwei::probes::forWindow(*timeline).debugDumpRowOrder(report + QStringLiteral(".before.txt"));
                    timeline->toggleSort(); // 与点排序按钮完全同一条路。
                    QTimer::singleShot(300, timeline, [timeline, report]() {
                        jiwei::probes::forWindow(*timeline).debugDumpRowOrder(report);
                        QCoreApplication::exit(0);
                    });
                });
                return QApplication::exec();
            }
            // --debug-timeline-search <报告>：连续输入后报“几次输入触发了几次重建”。
            const int timelineSearchArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-search")));
            if (timelineSearchArg >= 0 && timelineSearchArg + 1 < args.size()) {
                const QString report = args.at(timelineSearchArg + 1);
                timeline->show();
                QTimer::singleShot(1200, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugSearchDebounce(report);
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-timeline-mem <报告>：量"时间线自己占了多少、关掉之后释放了没有"。
            // 三拍：窗口已构造（还没 show）/ show 之后 / close 并销毁之后。第一拍包含
            // `reload()` 装配好的行与计划，第二拍再加上首屏控件；第三拍只剩进程本身。
            const int timelineMemArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-mem")));
            if (timelineMemArg >= 0 && timelineMemArg + 1 < args.size()) {
                const QString report = args.at(timelineMemArg + 1);
                auto *probes = &jiwei::probes::forWindow(*timeline);
                auto *lines = new QStringList;
                *lines << probes->debugMemorySnapshot(QStringLiteral("constructed"));
                // 与 `GoalsPage::onOpenTimeline` 同一条生命周期：关掉就销毁（否则量到的
                // "关闭后"只是隐藏，当然不降）。
                timeline->setAttribute(Qt::WA_DeleteOnClose);
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, probes, lines, report]() {
                    *lines << probes->debugMemorySnapshot(QStringLiteral("open"));
                    // 票 07：播一段视频再停——`afterStop` 是"停播把解码器还回去"的判据
                    // （相对 `open` 的增量 ≤ +60 MB）。没有视频夹具时这一拍照旧写
                    // `playedFile=<none>`，脚本据此跳过这半条断言而不是假装通过。
                    const QString played = probes->debugPlayFirstVideoForMemory();
                    *lines << QStringLiteral("playedFile=%1")
                                  .arg(played.isEmpty() ? QStringLiteral("<none>") : played);
                    // 窗口销毁之后再采：`destroyed` 发出时子控件已经拆完；`DeferredDelete`
                    // 那批（退役行 / 旧预览）再补跑一拍，避免把"还没轮到事件循环"当成泄漏。
                    QObject::connect(timeline, &QObject::destroyed, qApp, [lines, report]() {
                        QTimer::singleShot(0, qApp, [lines, report]() {
                            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                            lines->append(jiwei::probes::processMemoryLine(
                                QStringLiteral("afterClose")));
                            jiwei::writeProbeReport(report, *lines);
                            QCoreApplication::exit(0);
                        });
                    });
                    // 播放 1.5 秒（真解码器起得来），停播并给解码器一拍归还内存。
                    QTimer::singleShot(1500, timeline, [timeline, probes, lines]() {
                        probes->debugStopPlaybackForMemory();
                        QTimer::singleShot(500, timeline, [timeline, probes, lines]() {
                            *lines << probes->debugMemorySnapshot(QStringLiteral("afterStop"));
                            timeline->close();
                        });
                    });
                });
                return QApplication::exec();
            }
            // --debug-timeline-perf <file>：把"刷新一次列表"拆成取数 / 建控件两段计时
            const int timelinePerfArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-perf")));
            if (timelinePerfArg >= 0 && timelinePerfArg + 1 < args.size()) {
                const QString report = args.at(timelinePerfArg + 1);
                QTimer::singleShot(1500, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugPerfProbe(report);
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-dictation-timeline <报告> <wav|click> [add|edit]（票 08）：时间线的
            // 两个听写入口。`wav` = 不开麦克风，把一。16k WAV 喂进会话（真模型）；
            // `click` = 真的按一下那颗按钮（。能不能开。，无麦克风会报那一档）。
            const int dictationTimelineArg =
                int(probeArgs.indexOf(QStringLiteral("--debug-dictation-timeline")));
            if (dictationTimelineArg >= 0 && dictationTimelineArg + 2 < args.size()) {
                const QString report = args.at(dictationTimelineArg + 1);
                const QString source = args.at(dictationTimelineArg + 2);
                const QString mode =
                    (dictationTimelineArg + 3 < args.size()
                     && !args.at(dictationTimelineArg + 3).startsWith(QLatin1String("--")))
                        ? args.at(dictationTimelineArg + 3)
                        : QStringLiteral("edit");
                const bool edit = mode != QStringLiteral("add");
                timeline->show();
                QTimer::singleShot(600, timeline, [timeline, edit]() {
                    if (edit) {
                        jiwei::probes::forWindow(*timeline).debugStartEdit();
                    } else {
                        jiwei::probes::forWindow(*timeline).debugOpenInputPanel();
                    }
                });
                QTimer::singleShot(1400, timeline, [timeline, source, report, edit]() {
                    timeline->debugDictationTimeline(source, report, edit);
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-timeline-edit-probe <cancel|save> <file>：回。进编辑。。点取。保存"。
            // 等事件循环跑。*两拍**（按钮的。+ 数据监视。tick 的那。reload）再把内容列。
            // 控件树（含隐藏控件、未挂布局的孤儿、游离顶层小窗）写出来。可。--grab-page <png>。
            // 点前点后各抓一张（`<png>` 与它。`-before` 兄弟文件）。
            const int editProbeArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-edit-probe")));
            if (editProbeArg >= 0 && editProbeArg + 2 < args.size()) {
                const QString editAction = args.at(editProbeArg + 1);
                const QString editReport = args.at(editProbeArg + 2);
                const int editGrabArg = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
                const QString editShot = (editGrabArg >= 0 && editGrabArg + 1 < args.size())
                                             ? args.at(editGrabArg + 1)
                                             : QString();
                // --video-file <路径>：`<action>` 带 `-video` 时，这一个视频会被挂进编辑卡
                // （走 `pendingFromFiles`，与"挑一个视频"同一条路）
                const int editVideoArg = int(probeArgs.indexOf(QStringLiteral("--video-file")));
                const QString editVideo = (editVideoArg >= 0 && editVideoArg + 1 < args.size())
                                              ? args.at(editVideoArg + 1)
                                              : QString();
                // --file-attachment <路径>：`<action>` 带 `-file` 时，这一个"其它文件"会被挂进
                // 编辑卡（票 06：同一条 `pendingFromFiles`——"挂得上、且不复制进数据目录"）
                const int editFileArg = int(probeArgs.indexOf(QStringLiteral("--file-attachment")));
                const QString editFile = (editFileArg >= 0 && editFileArg + 1 < args.size())
                                             ? args.at(editFileArg + 1)
                                             : QString();
                // 这条探针在下面 `shown->show()` 之前就 return，所以得自己上屏：
                // 没上屏时布局不会收敛，量到的几何与抓图都不是用户看到的样子。
                // 探针自己等两拍并退出（它内部有嵌套事件循环，外面再套一层定时器只会打架）。
                timeline->show();
                QTimer::singleShot(1500, timeline,
                                   [timeline, editAction, editReport, editShot, editVideo, editFile]() {
                                       jiwei::probes::forWindow(*timeline).debugEditProbe(editAction, editReport, editShot,
                                                                editVideo, editFile);
                                       QCoreApplication::exit(0);
                                   });
                return QApplication::exec();
            }
            // --debug-timeline-video <file>：核对卡片上**视频缩略图真的画出来了**
            // （几何 + 抽帧结果 + 真实绘制次数 + 一张 grab 出来的 PNG）。
            // 走真实渲染路径：窗口上屏、按主键复用行、`grab()` 真的绘制一遍。
            const int timelineVideoProbeArg =
                int(probeArgs.indexOf(QStringLiteral("--debug-timeline-video")));
            if (timelineVideoProbeArg >= 0 && timelineVideoProbeArg + 1 < args.size()) {
                const QString report = args.at(timelineVideoProbeArg + 1);
                // --grab-page 也在这里处理：本分支在通用的抓图那段之前就 return 。
                // （与 `--debug-timeline-edit-probe` 同一条约定）。
                const int videoGrabArg = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
                const QString windowShot = (videoGrabArg >= 0 && videoGrabArg + 1 < args.size())
                                               ? args.at(videoGrabArg + 1)
                                               : QString();
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, report, windowShot]() {
                    jiwei::probes::forWindow(*timeline).debugDumpVideoRows(report);
                    if (!windowShot.isEmpty()) {
                        timeline->grab().save(windowShot);
                    }
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-timeline-files <file>：核对卡片上**其它文件那一行真的画出来了**（票 06）：
            // 几何 + 图标/角色 + 画出来的文件名与大小 + 真实绘制次数 + 每张卡片的 PNG。
            const int timelineFilesProbeArg =
                int(probeArgs.indexOf(QStringLiteral("--debug-timeline-files")));
            if (timelineFilesProbeArg >= 0 && timelineFilesProbeArg + 1 < args.size()) {
                const QString report = args.at(timelineFilesProbeArg + 1);
                const int filesGrabArg = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
                const QString windowShot = (filesGrabArg >= 0 && filesGrabArg + 1 < args.size())
                                               ? args.at(filesGrabArg + 1)
                                               : QString();
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, report, windowShot]() {
                    jiwei::probes::forWindow(*timeline).debugDumpFileRows(report);
                    if (!windowShot.isEmpty()) {
                        timeline->grab().save(windowShot);
                    }
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-file-actions <file>：把其它文件那一行右键里的**几项逐个真的触发一遍**
            // （打开 / 打开所在目录 / 复制路径 / 从条目移除，丢了的还多一项"重新定位"）
            // 并核对"点一下"的反馈判定。
            // **会真的写 goals.json**（"从条目移除"就是），务必配隔离的 APPDATA。
            const int fileActionsArg = int(probeArgs.indexOf(QStringLiteral("--debug-file-actions")));
            if (fileActionsArg >= 0 && fileActionsArg + 1 < args.size()) {
                const QString report = args.at(fileActionsArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugExerciseFileActions(report);
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-missing-attachments <报告> [--relocate-to <新路径>] [--switch-data-path <目录>]：
            // 核对**丢失附件**那套呈现真的画出来了（票 08）：数据里丢了几项 vs 卡片上标了几行
            // （两个数必须相等）、屏幕上那句"文件找不到了"、几何与真实绘制次数、右键动作清单，
            // 另把**切换数据目录**与**重新定位**各走一遍并采同一份报告。
            // 两条都会真的写盘（重定位写 goals.json），务必配隔离的 APPDATA。
            const int missingProbeArg =
                int(probeArgs.indexOf(QStringLiteral("--debug-missing-attachments")));
            if (missingProbeArg >= 0 && missingProbeArg + 1 < args.size()) {
                const QString report = args.at(missingProbeArg + 1);
                const int relocateArg = int(probeArgs.indexOf(QStringLiteral("--relocate-to")));
                const QString relocateTo = (relocateArg >= 0 && relocateArg + 1 < args.size())
                                               ? args.at(relocateArg + 1)
                                               : QString();
                const int switchArg = int(probeArgs.indexOf(QStringLiteral("--switch-data-path")));
                const QString switchTo = (switchArg >= 0 && switchArg + 1 < args.size())
                                             ? args.at(switchArg + 1)
                                             : QString();
                const int missingGrabArg = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
                const QString windowShot = (missingGrabArg >= 0 && missingGrabArg + 1 < args.size())
                                               ? args.at(missingGrabArg + 1)
                                               : QString();
                timeline->show();
                QTimer::singleShot(1500, timeline,
                                   [timeline, report, relocateTo, switchTo, windowShot]() {
                                       jiwei::probes::forWindow(*timeline).debugDumpMissingAttachments(report, relocateTo,
                                                                             switchTo);
                                       if (!windowShot.isEmpty()) {
                                           timeline->grab().save(windowShot);
                                       }
                                       QCoreApplication::exit(0);
                                   });
                return QApplication::exec();
            }
            // --debug-timeline-drop <报告> <文件…>：把一批**真实文件真的拖进输入框**（票 07）。
            //
            // 文件是这条 flag 后面的**所有**位置参数（遇到下一个 `--flag` 就停）：拖进来的
            // 文件可能有多个、路径里还可能带逗号与空格，所以不用分隔符拼一串。
            // 合成的是带本地文件 URL 的 QDropEvent，走的就是用户拖放那条事件路径；
            // 报告落盘后由这一条自己退出（与 `--debug-timeline-files` 同一条约定）。
            // `--drop-on-card`：落点从"文本框的视口"换成**整张卡**（接收面扩张那条路）。
            const int timelineDropArg = int(probeArgs.indexOf(QStringLiteral("--debug-timeline-drop")));
            if (timelineDropArg >= 0 && timelineDropArg + 1 < args.size()) {
                const QString report = args.at(timelineDropArg + 1);
                QStringList droppedFiles;
                for (int i = timelineDropArg + 2; i < args.size(); ++i) {
                    if (args.at(i).startsWith(QStringLiteral("--"))) {
                        break;
                    }
                    droppedFiles.append(args.at(i));
                }
                const bool onCard = probeArgs.has(QStringLiteral("--drop-on-card"));
                const int dropGrabArg = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
                const QString windowShot = (dropGrabArg >= 0 && dropGrabArg + 1 < args.size())
                                               ? args.at(dropGrabArg + 1)
                                               : QString();
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, droppedFiles, report, windowShot,
                                                    onCard]() {
                    jiwei::probes::forWindow(*timeline).debugDropFiles(droppedFiles, report, onCard);
                    if (!windowShot.isEmpty()) {
                        timeline->grab().save(windowShot);
                    }
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --debug-pending-preview <报告> <张数>：一张一张往添加面板粘贴图片，报每一拍的
            // 耗时、预览重建次数与原图缩放 / 小图复用计数（候选 05）。
            const int pendingPreviewArg = int(probeArgs.indexOf(QStringLiteral("--debug-pending-preview")));
            if (pendingPreviewArg >= 0 && pendingPreviewArg + 1 < args.size()) {
                const QString report = args.at(pendingPreviewArg + 1);
                const int count = pendingPreviewArg + 2 < args.size()
                                      ? qMax(1, args.at(pendingPreviewArg + 2).toInt())
                                      : 5;
                timeline->show();
                QTimer::singleShot(1200, timeline, [timeline, report, count]() {
                    jiwei::probes::forWindow(*timeline).debugPendingPreview(report, count);
                });
                return QApplication::exec();
            }
            // --debug-voice-recording <报告>：票 09 的录音探针——在**真机上**走一遍
            // "按下录音 → 录音中（按钮变停止、时长在走、取消可用）→ 取消不留文件 → 停止成为
            // 待存项 → 取消这一条把文件丢掉"，两个入口（添加面板 / 行内编辑卡）各走一遍，
            // 外加"没有麦克风"那一档（注入空设备）。**会写盘**（录音真的落进数据目录、
            // 编辑轮还会写 goals.json），务必配隔离的 APPDATA。
            // 这条探针**自己**收尾（它内部跑几段局部事件循环），所以这里不替它退。
            const int voiceProbeArg = int(probeArgs.indexOf(QStringLiteral("--debug-voice-recording")));
            if (voiceProbeArg >= 0 && voiceProbeArg + 1 < args.size()) {
                const QString report = args.at(voiceProbeArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline,
                                   [timeline, report]() { jiwei::probes::forWindow(*timeline).debugVoiceRecording(report); });
                return QApplication::exec();
            }
            // --debug-voice-player <报告>：票 10 的探针——真机走一遍语音的**内联播放**。
            // 卡片上就地播放/暂停、拖进度（拖到哪从哪播）、时长、点另一条时前一条自动停、
            // 列表整批重建之后不中断，并报出"当前在响的是谁"（只有一处持有：模型）。
            // 只读（不写 goals.json、不动 recordings/），但会真的开解码器。
            const int voicePlayerArg = int(probeArgs.indexOf(QStringLiteral("--debug-voice-player")));
            if (voicePlayerArg >= 0 && voicePlayerArg + 1 < args.size()) {
                const QString report = args.at(voicePlayerArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugVoicePlayer(report);
                    QCoreApplication::exit(0);
                });
                return QApplication::exec();
            }
            // --card-text-probe <报告>：卡片正文那条规矩（换行 / 最多 4 行 / 省略号 / 展开全文），
            // 走真的：报一遍 → 点一次「展开全文」→ 报一遍 → 再点一次回到收起。
            const int cardTextArg = int(probeArgs.indexOf(QStringLiteral("--card-text-probe")));
            if (cardTextArg >= 0 && cardTextArg + 1 < args.size()) {
                const QString report = args.at(cardTextArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline,
                                   [timeline, report]() { jiwei::probes::forWindow(*timeline).debugCardText(report); });
                return QApplication::exec();
            }
            // --card-toggle-paints <报告>：点一次「展开全文」，报这一下画了几帧（用户报的
            // "点展开更多会闪一下"）：一次开关只该画一帧，>1 就是中间状态也画了一帧。
            const int cardToggleArg = int(probeArgs.indexOf(QStringLiteral("--card-toggle-paints")));
            if (cardToggleArg >= 0 && cardToggleArg + 1 < args.size()) {
                const QString report = args.at(cardToggleArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline,
                                   [timeline, report]() { jiwei::probes::forWindow(*timeline).debugCardTogglePaints(report); });
                return QApplication::exec();
            }
            // --timeline-window-probe <报告>：只建屏幕上的行（滚到几个位置各报一遍）。
            const int rowWindowArg = int(probeArgs.indexOf(QStringLiteral("--timeline-window-probe")));
            if (rowWindowArg >= 0 && rowWindowArg + 1 < args.size()) {
                const QString report = args.at(rowWindowArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugRowWindow(report);
                });
                return QApplication::exec();
            }
            // --card-attachments-probe <报告>：附件很多的卡片收起几项、点「展开更多」后几项。
            const int cardAttachArg = int(probeArgs.indexOf(QStringLiteral("--card-attachments-probe")));
            if (cardAttachArg >= 0 && cardAttachArg + 1 < args.size()) {
                const QString report = args.at(cardAttachArg + 1);
                timeline->show();
                QTimer::singleShot(1500, timeline, [timeline, report]() {
                    jiwei::probes::forWindow(*timeline).debugCardAttachments(report);
                });
                return QApplication::exec();
            }
            // --debug-dump-timeline <file>：把关键控件几何写进文本（数值核对用）
            const int dumpTimelineArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-timeline")));
            if (dumpTimelineArg >= 0 && dumpTimelineArg + 1 < args.size()) {
                const QString dumpFile = args.at(dumpTimelineArg + 1);
                const bool alsoGrabbing = probeArgs.has(QStringLiteral("--grab-page"));
                // --debug-dump-repeat <n> <间隔ms>：连续 n 次把几何写进 <file> 的兄弟文件
                // （<file> 是第 1 份，之后是 <file>.2 / .3 …），由最后一份收尾退出。
                //
                // 用途：核对「窗口开着时数据变了会不会自己刷新」——进程外改数据文件的脚本
                // 与这段时间重叠，比较两份几何的 listContainer 高度即可判定（见
                // build/tools/test-datachange-watch.py）。一次性的 dump 抓不到这个时序。
                const int repeatArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-repeat")));
                int repeatCount = 1;
                int repeatInterval = 400;
                if (repeatArg >= 0 && repeatArg + 2 < args.size()) {
                    repeatCount = qMax(1, args.at(repeatArg + 1).toInt());
                    repeatInterval = qMax(50, args.at(repeatArg + 2).toInt());
                }
                // 1800ms：晚于窗口首次 showEvent 里的整窗尺寸换算，量到的才是最终几何
                QTimer::singleShot(1800, timeline, [timeline, dumpFile, alsoGrabbing, repeatCount]() {
                    jiwei::probes::forWindow(*timeline).dumpGeometry(dumpFile);
                    // 周期导出时不退出：由最后一个 tick 收尾（否则第一次导出就把事件循环停了，
                    // 后续几份永远写不出来）。
                    if (!alsoGrabbing && repeatCount <= 1) {
                        QCoreApplication::exit(0);
                    }
                });
                if (repeatCount > 1) {
                    auto *repeater = new QTimer(timeline);
                    repeater->setInterval(repeatInterval);
                    auto *tick = new int(2);
                    QObject::connect(repeater, &QTimer::timeout, timeline,
                                     [timeline, dumpFile, repeater, tick, repeatCount]() {
                                         if (*tick > repeatCount) {
                                             repeater->stop();
                                             QCoreApplication::exit(0);
                                             return;
                                         }
                                         jiwei::probes::forWindow(*timeline).dumpGeometry(screen::repeatFileName(dumpFile, *tick));
                                         ++(*tick);
                                     });
                    QTimer::singleShot(1800, timeline, [repeater]() { repeater->start(); });
                }
            }
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
