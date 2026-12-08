#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowAddGoal(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    Q_UNUSED(state);
        if (args.at(showArg + 1) == QStringLiteral("addgoal")) {
            auto *dialog = new jiwei::AddGoalDialog(QStringLiteral("添加目标"), &window);
            const int dumpArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-addgoal")));
            const int grabArg2 = int(probeArgs.indexOf(QStringLiteral("--grab-page")));
            const bool alsoGrabbing = grabArg2 >= 0 && grabArg2 + 1 < args.size();
            // --debug-addgoal-grow <n> <file>：往描述框灌 n 行（逐字符投递，与真实输入同一时机），
            // 记录输入框/输入卡/内容列高度与外层滚动位置，核对"框随内容长高"**以及**
            // "光标跑出视口时外层滚动条跟着走"（后者是用户反馈的缺陷）。
            const int growArg = int(probeArgs.indexOf(QStringLiteral("--debug-addgoal-grow")));
            const bool growing = growArg >= 0 && growArg + 2 < args.size();
            if (growing) {
                const int lineCount = args.at(growArg + 1).toInt();
                const QString report = args.at(growArg + 2);
                QTimer::singleShot(1000, dialog, [dialog, lineCount, report]() {
                    dialog->descriptionEdit()->setFocus();
                    QStringList lines;
                    auto caretBottomInViewport = [dialog]() {
                        const QRect caret = dialog->descriptionEdit()->cursorRect();
                        const QPoint inArea = dialog->descriptionEdit()->viewport()->mapTo(
                            dialog->scrollArea()->viewport(), caret.bottomLeft());
                        return inArea.y();
                    };
                    const int viewportH = dialog->scrollArea()->viewport()->height();
                    lines << QStringLiteral("viewportH=%1").arg(viewportH);
                    lines << QStringLiteral("header startEditH=%1 startCardH=%2 startContentH=%3 "
                                            "startRange=%4 startValue=%5 startCaretBottom=%6")
                                 .arg(dialog->descriptionEdit()->height())
                                 .arg(dialog->descriptionCardHeight())
                                 .arg(dialog->scrollContentHeight())
                                 .arg(dialog->verticalScrollRange())
                                 .arg(dialog->verticalScrollValue())
                                 .arg(caretBottomInViewport());
                    for (int i = 0; i < lineCount; ++i) {
                        const QString chunk = QStringLiteral("第%1行：核对输入框随内容长高之后，"
                                                             "光标是否被外层滚动条带进视野。\n")
                                                  .arg(i + 1);
                        for (const QChar &ch : chunk) {
                            const bool newline = ch == QLatin1Char('\n');
                            QKeyEvent press(QEvent::KeyPress,
                                            newline ? Qt::Key_Return : 0, Qt::NoModifier,
                                            QString(ch));
                            QApplication::sendEvent(dialog->descriptionEdit(), &press);
                        }
                        QApplication::processEvents();
                        QApplication::processEvents();
                    }
                    QEventLoop settle;
                    QTimer::singleShot(200, &settle, &QEventLoop::quit);
                    settle.exec();
                    const int caretBottom = caretBottomInViewport();
                    const int range = dialog->verticalScrollRange();
                    const int value = dialog->verticalScrollValue();
                    lines << QStringLiteral("endEditH=%1 endCardH=%2 endContentH=%3 endRange=%4 "
                                            "endValue=%5 endCaretBottom=%6")
                                 .arg(dialog->descriptionEdit()->height())
                                 .arg(dialog->descriptionCardHeight())
                                 .arg(dialog->scrollContentHeight())
                                 .arg(range)
                                 .arg(value)
                                 .arg(caretBottom);
                    lines << QStringLiteral("grew=%1")
                                 .arg(dialog->descriptionEdit()->height() > 100 ? 1 : 0);
                    lines << QStringLiteral("scrollFollowed=%1").arg(value > 0 ? 1 : 0);
                    lines << QStringLiteral("caretInViewport=%1")
                                 .arg(caretBottom >= 0 && caretBottom <= viewportH ? 1 : 0);
                    QFile out(report);
                    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                        out.write(lines.join(QLatin1Char('\n')).toUtf8());
                        out.write("\n");
                    }
                    QCoreApplication::exit(0);
                });
            }
            if (dumpArg >= 0 && dumpArg + 1 < args.size()) {
                const QString dumpFile = args.at(dumpArg + 1);
                // 单独用 --debug-dump-addgoal 时输出完就退出；与抓图/灌文本组合时由那条负责退出
                const bool somethingElseRuns = alsoGrabbing || growing;
                QTimer::singleShot(1200, dialog, [dialog, dumpFile, somethingElseRuns]() {
                    dialog->dumpGeometry(dumpFile);
                    if (!somethingElseRuns) {
                        QCoreApplication::exit(0);
                    }
                });
            }
            if (alsoGrabbing && !growing) {
                const QString file = args.at(grabArg2 + 1);
                QTimer::singleShot(1500, dialog, [dialog, file]() {
                    dialog->grab().save(file);
                    QCoreApplication::exit(0);
                });
            }
            // 用 show() + 外层 exec()，**不要**用 dialog.exec()：
            // exec() 会再开一个嵌套事件循环，退出定时器会先在内层循环里跑；
            // 探针统一用 QCoreApplication::exit(0) 退所有循环，但"只有一个主循环"
            // 仍然让时序最好推断（也避免内层循环挡住抓图定时器）。
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->show();
            return QApplication::exec();
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
