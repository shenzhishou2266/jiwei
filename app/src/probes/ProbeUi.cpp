#include "probes/ProbeUi.h"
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

int runUiProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;

    // --debug-dialog confirm|message <png> <txt> [--dialog-click <按钮文字>]：离屏渲染两个弹。
    // 并写几何文本（删除确认框 / 提示框，版式核对用）。
    // 。--dialog-click 时会延迟点一下该按钮并退出（核对确定/取消的返回码是否接对）。
    {
        const int dialogArg = int(probeArgs.indexOf(QStringLiteral("--debug-dialog")));
        if (dialogArg >= 0 && dialogArg + 3 < args.size()) {
            const QString kind = args.at(dialogArg + 1);
            const QString pngFile = args.at(dialogArg + 2);
            const QString textFile = args.at(dialogArg + 3);
            QString clickText;
            const int clickArg = int(probeArgs.indexOf(QStringLiteral("--dialog-click")));
            if (clickArg >= 0 && clickArg + 1 < args.size()) {
                clickText = args.at(clickArg + 1);
            }
            QTimer::singleShot(600, &window, [kind, pngFile, textFile, clickText]() {
                const auto scheduleClick = [clickText](QDialog *dialog) {
                    if (clickText.isEmpty()) {
                        return;
                    }
                    QTimer::singleShot(300, dialog, [dialog, clickText]() {
                        for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
                            if (button->text() == clickText) {
                                button->click();
                                return;
                            }
                        }
                    });
                };
                bool accepted = false;
                if (kind == QStringLiteral("message")) {
                    jiwei::MessageBoxWindow dialog(QStringLiteral("提示"),
                                                   QStringLiteral("图片已复制到剪贴板"));
                    dialog.show();
                    dialog.debugDump(pngFile, textFile);
                    scheduleClick(&dialog);
                    accepted = dialog.showMessage();
                } else if (kind == QStringLiteral("input")) {
                    jiwei::TextInputDialog dialog(
                        QStringLiteral("重命名区域"), QStringLiteral("区域标题"),
                        QStringLiteral("发生了什么"), QStringLiteral("重命名"), nullptr);
                    dialog.show();
                    jiwei::dialog_parts::debugDumpDialog(&dialog, pngFile, textFile);
                    scheduleClick(&dialog);
                    accepted = dialog.exec() == QDialog::Accepted;
                } else if (kind == QStringLiteral("menu")) {
                    // 板内右键菜单的版式（含子菜单箭头）：主菜单离屏抓一张就够。
                    jiwei::MenuPanel menu(nullptr, 12, true);
                    auto *roleMenu = new jiwei::MenuPanel(&menu, 12);
                    roleMenu->setTitle(QStringLiteral("类型"));
                    roleMenu->addAction(QStringLiteral("✓ 便签"));
                    roleMenu->addAction(QStringLiteral("问题"));
                    roleMenu->addAction(QStringLiteral("假设"));
                    roleMenu->addAction(QStringLiteral("结论"));
                    menu.addMenu(roleMenu);
                    auto *linkMenu = new jiwei::MenuPanel(&menu, 12);
                    linkMenu->setTitle(QStringLiteral("连线"));
                    linkMenu->addAction(QStringLiteral("从这张卡拉「支持」"));
                    menu.addMenu(linkMenu);
                    menu.addAction(QStringLiteral("存为决策"));
                    menu.addAction(QStringLiteral("插入到过程分析"));
                    menu.addSeparator();
                    menu.addAction(QStringLiteral("删除卡片"));
                    menu.show();
                    QCoreApplication::processEvents();
                    menu.grab().save(pngFile);
                    QFile geometry(textFile);
                    if (geometry.open(QIODevice::WriteOnly | QIODevice::Text)) {
                        geometry.write(QStringLiteral("menu=%1x%2\n")
                                           .arg(menu.width())
                                           .arg(menu.height())
                                           .toUtf8());
                    }
                    menu.close();
                    QCoreApplication::exit(0);
                    return;
                } else {
                    jiwei::ConfirmDialog dialog(QStringLiteral("确认删除"),
                                                QStringLiteral("确定要删除这条记录吗？"),
                                                QStringLiteral("删除"), nullptr, 200,
                                                QStringLiteral("取消"), true);
                    dialog.show();
                    dialog.debugDump(pngFile, textFile);
                    scheduleClick(&dialog);
                    accepted = dialog.exec() == QDialog::Accepted;
                }
                QFile report(textFile + QStringLiteral(".result"));
                if (report.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    report.write(accepted ? "accepted\n" : "rejected\n");
                }
                QCoreApplication::exit(0);
            });
            return QApplication::exec();
        }
    }

    // --debug-flash-startup <file>：连拍主窗口自己的"上屏第一帧"（进程刚起来、页面刚建好），
    // 用来核对暗色主题下启动主窗口会不会白闪。
    const int flashStartArg = int(probeArgs.indexOf(QStringLiteral("--debug-flash-startup")));
    if (flashStartArg >= 0 && flashStartArg + 1 < args.size()) {
        screen::startFlashBurst(args.at(flashStartArg + 1), 40);
        return QApplication::exec();
    }


    // --tray-menu-shot <png>：弹出托盘右键菜单并截图（核对菜单在明暗主题下的样子）
    {
        const int trayShotArg = int(probeArgs.indexOf(QStringLiteral("--tray-menu-shot")));
        if (trayShotArg >= 0 && trayShotArg + 1 < args.size()) {
            const QString shotFile = args.at(trayShotArg + 1);
            QTimer::singleShot(1500, &window, [&window, shotFile]() {
                if (auto *tray = window.trayIcon()) {
                    tray->debugShotContextMenu(shotFile);
                } else {
                    QCoreApplication::exit(0);
                }
            });
            return QApplication::exec();
        }
    }
    // --switch-theme <ms>[,<ms>...]：到点后原地切换明暗主题（调试/截图用）。
    // 用来核对"换主题只换颜色、控件不重建"：与直接以目标主题启动的结果应逐像素一致；
    // 传两个时间（如 800,1600）可以验证"切过去再切回来"的往返一致性。
    const int switchArg = int(probeArgs.indexOf(QStringLiteral("--switch-theme")));
    if (switchArg >= 0 && switchArg + 1 < args.size()) {
        const QStringList delays = args.at(switchArg + 1).split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString &item : delays) {
            const int delay = item.toInt();
            QTimer::singleShot(delay > 0 ? delay : 1000, &window,
                               [&window]() { window.applyTheme(!jiwei::Theme::isDark()); });
        }
    }
    return -1;
}

} // namespace probes
} // namespace jiwei
