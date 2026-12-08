#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowDetail(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    Q_UNUSED(state);
        if (args.at(showArg + 1) == QStringLiteral("detail")) {
            QString goalId = (showArg + 2 < args.size() && !args.at(showArg + 2).startsWith(QLatin1Char('-')))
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
            auto *goalsPage = window.findChild<jiwei::GoalsPage *>();
            const int grabArg3 = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
            // --debug-dump-detail <file>：把详情对话框的关键控件几何写进文件。
            // 用于核对版式间距（布局激活后才准，故延时执行）
            const int dumpArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-detail")));
            if (dumpArg >= 0 && dumpArg + 1 < args.size()) {
                const QString dumpFile = args.at(dumpArg + 1);
                // 单独用 --debug-dump-detail 时输出完就退出（README 里的用法即如此）；
                // 与 --grab-page 组合时由抓图那条负责退出，否则会抢在截图前把进程关掉。
                const bool alsoGrabbing = probeArgs.has(QStringLiteral("--grab-page"));
                QTimer::singleShot(1200, [dumpFile, alsoGrabbing]() {
                    for (QWidget *top : QApplication::topLevelWidgets()) {
                        if (auto *dialog = qobject_cast<jiwei::GoalDetailDialog *>(top)) {
                            dialog->dumpGeometry(dumpFile);
                            break;
                        }
                    }
                    if (!alsoGrabbing) {
                        QCoreApplication::exit(0);
                    }
                });
            }
            if (goalsPage != nullptr && !goalId.isEmpty() && grabArg3 >= 0 && grabArg3 + 1 < args.size()) {
                const QString file3 = args.at(grabArg3 + 1);
                // --grab-delayed：先让对话框真正上屏、完成布局与文档重排再截图。
                // 默认是在 exec() 之前排的定时器，那时对话框还没上屏，抓到的可能是
                // 布局/文档重排前的中间状态（实测多行输入框会少画几行文字）。
                const int delay = probeArgs.has(QStringLiteral("--grab-delayed")) ? 3000 : 1500;
                QTimer::singleShot(delay, [file3]() {
                    for (QWidget *top : QApplication::topLevelWidgets()) {
                        if (auto *dialog = qobject_cast<QDialog *>(top); dialog != nullptr && dialog->isVisible()) {
                            dialog->grab().save(file3);
                            dialog->close();
                            break;
                        }
                    }
                    QCoreApplication::exit(0);
                });
            }
            if (goalsPage != nullptr && !goalId.isEmpty()) {
                // --debug-detail-save <后缀> <类型>：延时走一次"保存"（端到端验证保存链路）
                const int saveArg = int(probeArgs.indexOf(QStringLiteral("--debug-detail-save")));
                if (saveArg >= 0 && saveArg + 1 < args.size()) {
                    const QString suffix = args.at(saveArg + 1);
                    const int type = (saveArg + 2 < args.size()) ? args.at(saveArg + 2).toInt() : -1;
                    QTimer::singleShot(1200, [suffix, type]() {
                        for (QWidget *top : QApplication::topLevelWidgets()) {
                            if (auto *dialog = qobject_cast<jiwei::GoalDetailDialog *>(top)) {
                                dialog->debugSave(suffix, type);
                                break;
                            }
                        }
                        // 保存（含落盘）走完再退出，让 README 里这条命令能一步跑完
                        QTimer::singleShot(600, qApp, &QApplication::quit);
                    });
                }
                // --debug-flash <file>：连拍"开详情"的全过程（从详情上屏之前就开始，5ms 一帧），
                // 逐帧记录标题栏/客户区亮度，用来判断暗色主题下上屏瞬间到底哪一块在闪。
                // 连拍必须在"开详情"之前起：白闪只在最初几帧，晚一拍就抓不到了。
                const int flashArg = int(probeArgs.indexOf(QStringLiteral("--debug-flash")));
                const bool flashProbe = flashArg >= 0 && flashArg + 1 < args.size();
                if (flashProbe) {
                    const QString report = args.at(flashArg + 1);
                    // --flash-via-menu：复现"目标页右键卡片 → 菜单点详情"这条真实流程
                    // （用户反馈的闪白只在这条路径上出现）。
                    //
                    // 两种路径都先等 1.2s：进程刚起来时主窗口自己也还没画上（主窗口的
                    // "上屏第一帧"同样是空白），不等的话量到的是主窗口的启动闪白，分不清
                    // 到底是哪个窗口在闪。
                    const bool viaMenu = probeArgs.has(QStringLiteral("--flash-via-menu"));
                    if (viaMenu) {
                        QPointer<jiwei::GoalCard> card = forGoalsPage(*goalsPage).debugCard(goalId);
                        if (card != nullptr) {
                            QTimer::singleShot(1200, qApp, [card, report]() {
                                if (card == nullptr) {
                                    QCoreApplication::exit(0);
                                    return;
                                }
                                screen::startFlashBurst(report, 60);
                                // 菜单弹出后点"详情"（菜单 exec 阻塞在下面那行里，用定时器）
                                QTimer *waiter = new QTimer;
                                waiter->setInterval(5);
                                QObject::connect(waiter, &QTimer::timeout, waiter, [waiter]() {
                                    for (QWidget *w : QApplication::topLevelWidgets()) {
                                        if (auto *menu = qobject_cast<QMenu *>(w);
                                            menu != nullptr && menu->isVisible()) {
                                            for (QAction *action : menu->actions()) {
                                                if (action->text() == QStringLiteral("详情")) {
                                                    waiter->stop();
                                                    action->trigger();
                                                    return;
                                                }
                                            }
                                        }
                                    }
                                });
                                waiter->start();
                                // 投递右键事件（菜单 exec 会阻塞在这一行里）
                                QContextMenuEvent event(
                                    QContextMenuEvent::Mouse, QPoint(card->width() / 2, 10),
                                    card->contextMenuTarget()->mapToGlobal(
                                        QPoint(card->width() / 2, 10)));
                                QApplication::sendEvent(card->contextMenuTarget(), &event);
                                waiter->stop();
                                waiter->deleteLater();
                            });
                            return QApplication::exec();
                        }
                    }
                    QTimer::singleShot(1200, qApp, [goalsPage, goalId, report]() {
                        screen::startFlashBurst(report, 60);
                        forGoalsPage(*goalsPage).openGoalDetail(goalId);
                    });
                    return QApplication::exec();
                }
                // --debug-modeless <file>：核对"非模态 + 输入框随内容长高"两件事：
                // 打开后主窗口应仍可用（isEnabled），对话框存在时不应阻塞事件循环。
                // 往描述框里追加多行文字后，输入卡应跟着变高。
                const int modelessArg = int(probeArgs.indexOf(QStringLiteral("--debug-modeless")));
                if (modelessArg >= 0 && modelessArg + 1 < args.size()) {
                    const QString report = args.at(modelessArg + 1);
                    QTimer::singleShot(1000, [&window, report]() {
                        jiwei::GoalDetailDialog *dialog = nullptr;
                        for (QWidget *top : QApplication::topLevelWidgets()) {
                            if (auto *d = qobject_cast<jiwei::GoalDetailDialog *>(top)) {
                                dialog = d;
                                break;
                            }
                        }
                        if (dialog == nullptr) {
                            const QList<jiwei::GoalDetailDialog *> found =
                                window.findChildren<jiwei::GoalDetailDialog *>();
                            if (!found.isEmpty()) {
                                dialog = found.first();
                            }
                        }
                        QStringList lines;
                        if (dialog != nullptr) {
                            // 模拟用户打字：逐字符投递按键（与真实输入同一时机），记录多行输入
                            // 框的高度。期望行为：随内容长高（输入框），
                            // 且外层滚动区出现细滚动条——不是"框内滚动/固定高度"。
                            dialog->focusDescription();
                            QApplication::processEvents();
                            // 非模态核对：详情开着时主窗口必须仍可用（非模态而非模态对话框）
                            lines << QStringLiteral("mainWindowEnabled=%1")
                                         .arg(window.isEnabled() ? 1 : 0);
                            const int startHeight = dialog->descriptionCardHeight();
                            lines << QStringLiteral("startHeight=%1").arg(startHeight);
                            for (int i = 0; i < 10; ++i) {
                                const QString chunk =
                                    QStringLiteral("第%1行：验证多行输入框是否随内容长高。\n").arg(i + 1);
                                for (const QChar &ch : chunk) {
                                    // 换行要按真正的 Return 键投递：QKeyEvent(key=0, text="\n")
                                    // 会被文本控件当成非可打印字符丢掉（实测 10 个换行全没进去）
                                    const bool newline = ch == QLatin1Char('\n');
                                    QKeyEvent press(QEvent::KeyPress,
                                                    newline ? Qt::Key_Return : 0,
                                                    Qt::NoModifier, QString(ch));
                                    QApplication::sendEvent(dialog->descriptionEdit(), &press);
                                }
                                QApplication::processEvents();
                                QApplication::processEvents();
                            }
                            // 布局是逐级冒泡的（输入框→输入卡→内容列→滚动区），一次事件循。
                            // 未必收敛到终值；这里让事件循环真正跑 200ms 再量，避免量到中间态。
                            QEventLoop settle;
                            QTimer::singleShot(200, &settle, &QEventLoop::quit);
                            settle.exec();
                            const int endHeight = dialog->descriptionCardHeight();
                            lines << QStringLiteral("endHeight=%1").arg(endHeight);
                            lines << QStringLiteral("grew=%1")
                                         .arg(endHeight > startHeight ? 1 : 0);
                            lines << QStringLiteral("scrollRange=%1")
                                         .arg(dialog->verticalScrollRange());
                            // 再全选删除：收缩方向也要跟着回来（不能只长不缩）
                            QKeyEvent selectAll(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier,
                                                QStringLiteral("a"));
                            QApplication::sendEvent(dialog->descriptionEdit(), &selectAll);
                            QKeyEvent remove(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier,
                                             QString());
                            QApplication::sendEvent(dialog->descriptionEdit(), &remove);
                            QApplication::processEvents();
                            QEventLoop shrink;
                            QTimer::singleShot(200, &shrink, &QEventLoop::quit);
                            shrink.exec();
                            const int afterDelete = dialog->descriptionCardHeight();
                            lines << QStringLiteral("afterDeleteHeight=%1").arg(afterDelete);
                            lines << QStringLiteral("shrank=%1")
                                         .arg(afterDelete < endHeight ? 1 : 0);
                        } else {
                            lines << QStringLiteral("dialogPresent=0");
                        }
                        QFile out(report);
                        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                            out.write(lines.join(QLatin1Char('\n')).toUtf8());
                            out.write("\n");
                        }
                        QCoreApplication::exit(0);
                    });
                }
                const bool modelessProbe = modelessArg >= 0 && modelessArg + 1 < args.size();
                // --debug-detail-duration <file> <waitMs>：详情窗时长刷新判据（候选 02）。
                //
                // 两拍写同一份报告（第二拍把 `phase=open` 与 `phase=end` 都写上）：
                //   * t=1.2s（详情已上屏）：open 的 `durationLoads` 与标签；
                //   * t=1.2s+waitMs：end 的同一组字段 + `loadDelta` / `labelChanged=1`。
                // 脚本在这两拍之间从**进程外**写 goals.json 或 sessions.json，据此断言：
                // 空闲 0 次加载、goals 写一次恰好加载一次、sessions 写一次不加载。
                // 标签用 base64 带出（含中文与空格，避免按空白切字段时被拆散）。
                const int durationArg = int(probeArgs.indexOf(QStringLiteral("--debug-detail-duration")));
                const bool durationProbe = durationArg >= 0 && durationArg + 1 < args.size();
                if (durationProbe) {
                    const QString report = args.at(durationArg + 1);
                    const int waitMs = (durationArg + 2 < args.size())
                                           ? qMax(500, args.at(durationArg + 2).toInt())
                                           : 6000;
                    QTimer::singleShot(1200, qApp, [report, waitMs]() {
                        jiwei::GoalDetailDialog *dialog = nullptr;
                        for (QWidget *top : QApplication::topLevelWidgets()) {
                            if (auto *d = qobject_cast<jiwei::GoalDetailDialog *>(top)) {
                                dialog = d;
                                break;
                            }
                        }
                        if (dialog == nullptr) {
                            writeProbeReport(report, {QStringLiteral("dialogPresent=0")});
                            QCoreApplication::exit(0);
                            return;
                        }
                        const qint64 openLoads = dialog->durationLoads();
                        const QString openLabel = dialog->durationLabelText();
                        const QString openLine =
                            QStringLiteral("phase=open durationLoads=%1 durationLabelB64=%2")
                                .arg(openLoads)
                                .arg(QString::fromLatin1(openLabel.toUtf8().toBase64()));
                        writeProbeReport(report, {openLine});
                        QPointer<jiwei::GoalDetailDialog> guard(dialog);
                        QTimer::singleShot(waitMs, qApp, [report, guard, openLoads, openLabel,
                                                          openLine]() {
                            QStringList lines{openLine};
                            if (guard != nullptr) {
                                const qint64 endLoads = guard->durationLoads();
                                const QString endLabel = guard->durationLabelText();
                                lines << QStringLiteral(
                                             "phase=end durationLoads=%1 durationLabelB64=%2 "
                                             "loadDelta=%3 labelChanged=%4")
                                             .arg(endLoads)
                                             .arg(QString::fromLatin1(
                                                 endLabel.toUtf8().toBase64()))
                                             .arg(endLoads - openLoads)
                                             .arg(endLabel != openLabel ? 1 : 0);
                            } else {
                                lines << QStringLiteral("dialogPresent=0");
                            }
                            writeProbeReport(report, lines);
                            QCoreApplication::exit(0);
                        });
                    });
                }
                // --debug-detail-perf <file>：详情页性能量化（内容多时打字/滚动/重绘各要多久）。
                // 分别灌入 N 行文本后量：一次按键（含插入 + 事件循环）、滚动一步 + 同步重绘一帧、
                // 纯重绘一帧，以及按需刷新一次累计时长（goals.json 变了才跑）的耗时。
                // 改性能前后各跑一次即可对比。
                const int perfArg = int(probeArgs.indexOf(QStringLiteral("--debug-detail-perf")));
                if (perfArg >= 0 && perfArg + 1 < args.size()) {
                    const QString report = args.at(perfArg + 1);
                    QTimer::singleShot(1000, qApp, [&window, report]() {
                        jiwei::GoalDetailDialog *dialog = nullptr;
                        for (QWidget *top : QApplication::topLevelWidgets()) {
                            if (auto *d = qobject_cast<jiwei::GoalDetailDialog *>(top)) {
                                dialog = d;
                                break;
                            }
                        }
                        if (dialog == nullptr) {
                            const QList<jiwei::GoalDetailDialog *> found =
                                window.findChildren<jiwei::GoalDetailDialog *>();
                            if (!found.isEmpty()) {
                                dialog = found.first();
                            }
                        }
                        QStringList lines;
                        if (dialog != nullptr) {
                            QTextEdit *edit = dialog->descriptionEdit();
                            QScrollArea *scroll = dialog->scrollArea();
                            auto settle = [](int ms) {
                                QEventLoop loop;
                                QTimer::singleShot(ms, &loop, &QEventLoop::quit);
                                loop.exec();
                            };
                            // render() 把控件树画进离屏图（不含上屏 flush）：量的才是"绘制成本"。
                            // repaint() 是最坏情况下的一整帧（含 flush）。
                            const qreal dpr = scroll->viewport()->devicePixelRatioF();
                            auto renderUs = [scroll, dpr]() {
                                QImage canvas(scroll->viewport()->size() * dpr,
                                              QImage::Format_ARGB32_Premultiplied);
                                canvas.setDevicePixelRatio(dpr);
                                QElapsedTimer timer;
                                timer.start();
                                for (int i = 0; i < 10; ++i) {
                                    QPainter painter(&canvas);
                                    scroll->viewport()->render(&painter);
                                }
                                return timer.nsecsElapsed() / 1000 / 10;
                            };
                            auto paintFrameUs = [scroll]() {
                                QElapsedTimer timer;
                                timer.start();
                                for (int i = 0; i < 20; ++i) {
                                    scroll->viewport()->repaint();
                                }
                                return timer.nsecsElapsed() / 1000 / 20;
                            };
                            auto fillLines = [&](int lineCount, const QString &body) {
                                QString text;
                                text.reserve(lineCount * (body.size() + 8));
                                for (int i = 0; i < lineCount; ++i) {
                                    text += QStringLiteral("第%1行：").arg(i + 1);
                                    text += body;
                                    text += QLatin1Char('\n');
                                }
                                edit->setPlainText(text);
                                settle(400);
                            };
                            const QString body =
                                QStringLiteral("性能测量用的目标描述文本，长度接近真实使用的一行。");
                            // 一步滚动 = 设值 + 立刻跑事件循环（与真实滚轮/拖动同一节奏）
                            auto scrollStepUs = [scroll]() {
                                constexpr int steps = 20;
                                QScrollBar *bar = scroll->verticalScrollBar();
                                bar->setValue(0);
                                QElapsedTimer timer;
                                timer.start();
                                for (int i = 0; i < steps; ++i) {
                                    bar->setValue(bar->value() + 40);
                                    QApplication::processEvents();
                                }
                                return timer.nsecsElapsed() / 1000 / steps;
                            };
                            for (int lineCount : {50, 500, 2000}) {
                                fillLines(lineCount, body);
                                // 打字：末尾逐字符插入 + 事件循环（与真实输入同一时机）
                                constexpr int kKeys = 20;
                                QElapsedTimer keyTimer;
                                keyTimer.start();
                                for (int i = 0; i < kKeys; ++i) {
                                    edit->moveCursor(QTextCursor::End);
                                    QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier,
                                                    QStringLiteral("字"));
                                    QApplication::sendEvent(edit, &press);
                                    QApplication::processEvents();
                                }
                                const qint64 keyUs = keyTimer.nsecsElapsed() / 1000 / kKeys;
                                // 打满一整行（约 40 字）的耗时：包含"换行把内容列撑高"的那次重排
                                edit->moveCursor(QTextCursor::End);
                                const QString fullLine = body + QLatin1Char('\n');
                                QElapsedTimer lineTimer;
                                lineTimer.start();
                                for (const QChar &ch : fullLine) {
                                    QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier,
                                                    QString(ch));
                                    QApplication::sendEvent(edit, &press);
                                    QApplication::processEvents();
                                }
                                const qint64 lineUs =
                                    lineTimer.nsecsElapsed() / 1000 / qMax(1, fullLine.size());
                                // 滚动一步（真实节奏）；再量"强制整帧重绘"作为上限参。
                                const qint64 scrollUs = scrollStepUs();
                                constexpr int kSteps = 20;
                                QElapsedTimer paintTimer;
                                paintTimer.start();
                                for (int i = 0; i < kSteps; ++i) {
                                    scroll->viewport()->repaint();
                                }
                                const qint64 paintUs = paintTimer.nsecsElapsed() / 1000 / kSteps;
                                lines << QStringLiteral(
                                             "lines=%1 cardHeight=%2 key=%3us line=%4us "
                                             "scrollStep=%5us paintFrame=%6us renderFrame=%7us")
                                             .arg(lineCount)
                                             .arg(dialog->descriptionCardHeight())
                                             .arg(keyUs)
                                             .arg(lineUs)
                                             .arg(scrollUs)
                                             .arg(paintUs)
                                             .arg(renderUs());
                            }
                            // durationRefresh 现在的含义是"goals.json 真的变了时刷新一次"的
                            // 成本（一次窄查询 = 一次整份解析），不再代表每秒常驻开销。
                            lines << QStringLiteral("durationRefresh=%1us durationLoads=%2")
                                         .arg(dialog->debugDurationRefreshMicros(10))
                                         .arg(dialog->durationLoads());
                            // 同一段文字直接画进 QImage（不经控件）：如果也这么慢，就是字体
                            // 字形绘制本身的成本（与控件/QSS/透明底无关）
                            auto drawTextUs = [scroll, dpr, &body](QFont font) {
                                QImage canvas(scroll->viewport()->size() * dpr,
                                              QImage::Format_ARGB32_Premultiplied);
                                canvas.setDevicePixelRatio(dpr);
                                QElapsedTimer timer;
                                timer.start();
                                for (int i = 0; i < 10; ++i) {
                                    QPainter painter(&canvas);
                                    painter.setFont(font);
                                    painter.setPen(Qt::white);
                                    for (int line = 0; line < 40; ++line) {
                                        painter.drawText(QPointF(12, 19.0 * (line + 1)), body);
                                    }
                                }
                                return timer.nsecsElapsed() / 1000 / 10;
                            };
                            const QFont baseFont = edit->font();
                            lines << QStringLiteral("glyphs plain=%1us").arg(drawTextUs(baseFont));
                            // 拆解"一帧几 ms"花在哪儿：整页 vs 去掉多行输入框（当前停在 2000 行档）
                            lines << QStringLiteral("breakdown renderBaseline=%1us paintBaseline=%2us")
                                         .arg(renderUs())
                                         .arg(paintFrameUs());
                            const QList<QTextEdit *> edits = dialog->findChildren<QTextEdit *>();
                            for (QTextEdit *textEdit : edits) {
                                textEdit->hide();
                            }
                            lines << QStringLiteral("breakdown renderNoEdit=%1us paintNoEdit=%2us")
                                         .arg(renderUs())
                                         .arg(paintFrameUs());
                            for (QTextEdit *textEdit : edits) {
                                textEdit->show();
                            }
                            lines << QStringLiteral("edits=%1").arg(edits.size());
                        } else {
                            lines << QStringLiteral("dialogPresent=0");
                        }
                        QFile out(report);
                        if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                            out.write(lines.join(QLatin1Char('\n')).toUtf8());
                            out.write("\n");
                        }
                        QCoreApplication::exit(0);
                    });
                }
                const bool perfProbe = perfArg >= 0 && perfArg + 1 < args.size();
                forGoalsPage(*goalsPage).openGoalDetail(goalId);
                if (flashProbe || modelessProbe || perfProbe || durationProbe) {
                    return QApplication::exec();
                }
            }
            return QApplication::exec();
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
