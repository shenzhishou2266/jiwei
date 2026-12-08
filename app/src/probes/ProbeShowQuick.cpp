#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowQuick(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    QWidget *&shown = state.shown;
        if (args.at(showArg + 1) == QStringLiteral("quick")) {
            auto *quick = new jiwei::QuickTimelineInputWindow(*context, QStringLiteral("global-goal"));
            shown = quick;
            // --quick-combo：展开类型下拉（截图核对"点开下拉"的形态）
            if (probeArgs.has(QStringLiteral("--quick-combo"))) {
                QTimer::singleShot(800, quick, [quick]() { quick->debugOpenTypeCombo(); });
            }
            // --quick-move x,y：把窗口挪到指定屏幕位置（截图时避开主窗口遮挡）
            const int quickMoveArg = int(probeArgs.indexOf(QStringLiteral("--quick-move")));
            if (quickMoveArg >= 0 && quickMoveArg + 1 < args.size()) {
                const QStringList xy = args.at(quickMoveArg + 1).split(QLatin1Char(','));
                if (xy.size() == 2) {
                    const QPoint pos(xy.at(0).toInt(), xy.at(1).toInt());
                    QTimer::singleShot(1200, quick, [quick, pos]() { quick->move(pos); });
                }
            }
            // --debug-dump-quick <file>：把关键控件几何写进文本（数值核对用）
            const int dumpQuickArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-quick")));
            if (dumpQuickArg >= 0 && dumpQuickArg + 1 < args.size()) {
                const QString dumpFile = args.at(dumpQuickArg + 1);
                const bool alsoGrabbing = probeArgs.has(QStringLiteral("--grab-page"));
                QTimer::singleShot(1800, quick, [quick, dumpFile, alsoGrabbing]() {
                    quick->dumpGeometry(dumpFile);
                    if (!alsoGrabbing) {
                        QCoreApplication::exit(0);
                    }
                });
            }
            // --debug-quick-attachments <报告> <文件…>（票 12）：快速记录窗里把**四类附件**
            // 走一遍真的——真的拖一批文件进来、真的粘贴一张图、真的按录音/停止，再点**保存**
            // 那颗按钮；外加"空条目那一次"（另开一个同样的窗口什么都不填点保存）。
            //
            // 文件是这条 flag 后面的**所有**位置参数（遇到下一个 `--flag` 就停），与
            // `--debug-timeline-drop` 同一条约定（路径里可能有逗号与空格，不用分隔符拼一串）。
            // **会写盘**（goals.json + 数据目录里的图片与录音），务必配隔离的 APPDATA。
            // 这条探针**自己**收尾（它内部跑几段局部事件循环），所以这里不替它退。
            const int quickAttachArg = int(probeArgs.indexOf(QStringLiteral("--debug-quick-attachments")));
            if (quickAttachArg >= 0 && quickAttachArg + 1 < args.size()) {
                const QString report = args.at(quickAttachArg + 1);
                QStringList attachedFiles;
                for (int i = quickAttachArg + 2; i < args.size(); ++i) {
                    if (args.at(i).startsWith(QStringLiteral("--"))) {
                        break;
                    }
                    attachedFiles.append(args.at(i));
                }
                quick->show();
                QTimer::singleShot(1200, quick, [quick, attachedFiles, report]() {
                    quick->debugAttachments(attachedFiles, report); // 它自。quit（见那个方法）
                });
                return QApplication::exec();
            }
            // --debug-dictation <报告> <wav>（票 08）：不开麦克风，用真模型走一遍听写链路。
            const int dictationArg = int(probeArgs.indexOf(QStringLiteral("--debug-dictation")));
            if (dictationArg >= 0 && dictationArg + 2 < args.size()) {
                const QString report = args.at(dictationArg + 1);
                const QString wav = args.at(dictationArg + 2);
                quick->show();
                QTimer::singleShot(1200, quick, [quick, report, wav]() {
                    quick->debugDictation(wav, report); // 它自。quit
                });
                return QApplication::exec();
            }
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
