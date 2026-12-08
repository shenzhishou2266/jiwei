#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowVideo(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    QWidget *&shown = state.shown;
        if (args.at(showArg + 1) == QStringLiteral("video")) {
            // --show video [--video-file <路径>]：视频播放窗（版式核对用）。
            // 控件条上那几样（播放/暂停、可定位的进度、音量、全屏、打开所在目录）都在这一窗里。
            // "关闭"不在（系统标题栏已有 ✕，关窗走 ✕ 与 Esc）。
            const int videoFileArg = int(probeArgs.indexOf(QStringLiteral("--video-file")));
            const QString videoPath = (videoFileArg >= 0 && videoFileArg + 1 < args.size())
                                          ? args.at(videoFileArg + 1)
                                          : QString();
            auto *player = new jiwei::VideoPlayerWindow(
                videoPath, nullptr, context != nullptr ? context->playback : nullptr);
            shown = player;
            // --video-clicks <n>：点 n 次播放/暂停（负数为**按 Esc 关窗**）
            const int videoClicksArg = int(probeArgs.indexOf(QStringLiteral("--video-clicks")));
            if (videoClicksArg >= 0 && videoClicksArg + 1 < args.size()) {
                const int clicks = args.at(videoClicksArg + 1).toInt();
                QTimer::singleShot(1200, player,
                                   [player, clicks]() { player->debugClickPlayPause(clicks); });
            }
            // --video-fullscreen：上屏后点一次全屏按钮（与用户点它同一条路）。用来核。
            // 全屏版式、画面居中，以及"无操作 2.8 秒后控件条收起"。
            if (probeArgs.has(QStringLiteral("--video-fullscreen"))) {
                QTimer::singleShot(1200, player,
                                   [player]() { player->debugToggleFullscreen(); });
            }
            // --debug-dump-video <file>：控件条那几样的几何 + 时长/播放状态 + 同名 .png
            const int dumpVideoArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-video")));
            if (dumpVideoArg >= 0 && dumpVideoArg + 1 < args.size()) {
                const QString dumpFile = args.at(dumpVideoArg + 1);
                const bool alsoGrabbing = probeArgs.has(QStringLiteral("--grab-page"));
                QTimer::singleShot(1800, player, [player, dumpFile, alsoGrabbing]() {
                    player->dumpGeometry(dumpFile);
                    if (!alsoGrabbing) {
                        QCoreApplication::exit(0);
                    }
                });
            }
            // --video-controls <file>：控件条那几样逐个真的点一遍（"都在且工作"的判据）。
            // 这条探针同样在 `shown->show()` 之前 return，所以自己上屏——`showFullScreen()`
            // 与播放状态都要在真窗口上才说得准（没上屏时 `isFullScreen()` 读回来是假）。
            const int videoControlsArg = int(probeArgs.indexOf(QStringLiteral("--video-controls")));
            if (videoControlsArg >= 0 && videoControlsArg + 1 < args.size()) {
                const QString report = args.at(videoControlsArg + 1);
                player->show();
                QTimer::singleShot(1200, player, [player, report]() {
                    player->debugExerciseControls(report);
                });
                return QApplication::exec();
            }
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
