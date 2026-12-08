#include "probes/ProbeShowWindows.h"
#include "probes/ProbeShowCommon.h"

namespace jiwei
{
namespace probes
{

int runShowViewer(RunContext &ctx, int showArg, ShowState &state)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    QWidget *&shown = state.shown;
        if (args.at(showArg + 1) == QStringLiteral("viewer")) {
            // --show viewer：图片查看窗（版式核对用）。默认造一张带边角标记的测试图。
            // 便于看出缩放/居中的落点；`--viewer-image <file>` 改用**路径入口**打开一张真。
            // （架构审查候选 6：核对 24MP 进来之后显示位图是否被缩到预算内）。
            const int viewerImageArg = int(probeArgs.indexOf(QStringLiteral("--viewer-image")));
            const bool viewerFromFile =
                viewerImageArg >= 0 && viewerImageArg + 1 < args.size();
            // --viewer-owner：先开时间线窗，再让查看窗以它为打开来源（复现"从时间线里点图
            // 打开"这条真实路径——查看窗是独立顶层窗，打开时居中在时间线窗上；owner 只作
            // 居中参考，关掉时间线窗不会带走查看窗。
            QWidget *viewerParent = nullptr;
            if (probeArgs.has(QStringLiteral("--viewer-owner"))) {
                auto *owner = new jiwei::TimelineWindow(*context, QStringLiteral("global-goal"),
                                                        QStringLiteral("全局目标"));
                owner->setAttribute(Qt::WA_DeleteOnClose);
                owner->show();
                viewerParent = owner;
            }
            jiwei::ImageViewerWindow *viewer = nullptr;
            if (viewerFromFile) {
                viewer = new jiwei::ImageViewerWindow(args.at(viewerImageArg + 1),
                                                      context->dataPath, QString(), viewerParent);
            } else {
                QImage probe(800, 600, QImage::Format_ARGB32);
                probe.fill(QColor(0x93, 0xC5, 0xFD));
                {
                    QPainter painter(&probe);
                    painter.fillRect(0, 0, 40, 40, QColor(0xEF, 0x44, 0x44));
                    painter.fillRect(probe.width() - 40, 0, 40, 40, QColor(0x10, 0xB9, 0x81));
                    painter.fillRect(0, probe.height() - 40, 40, 40, QColor(0x3B, 0x82, 0xF6));
                    painter.fillRect(probe.width() - 40, probe.height() - 40, 40, 40,
                                     QColor(0xF5, 0x9E, 0x0B));
                    painter.end();
                }
                viewer = new jiwei::ImageViewerWindow(probe, context->dataPath, QString(),
                                                      viewerParent);
            }
            shown = viewer;
            if (viewerParent != nullptr) {
                // shown 交给查看窗后，查看窗关掉时把这条探针的时间线窗一并收掉
                // （查看窗本身不归时间线所有，见 ImageViewerWindow 的构造注释）。
                QObject::connect(viewer, &QObject::destroyed, viewerParent,
                                 [viewerParent]() { viewerParent->close(); });
            }
            // --viewer-probe <file>：把查看窗的上屏状态写进文本（isVisible/几何/窗口标志），
            // 用来核对"以另一个窗口为父创建"时它有没有真的上屏
            const int viewerProbeArg = int(probeArgs.indexOf(QStringLiteral("--viewer-probe")));
            if (viewerProbeArg >= 0 && viewerProbeArg + 1 < args.size()) {
                const QString probeFile = args.at(viewerProbeArg + 1);
                QTimer::singleShot(2200, viewer, [viewer, probeFile, viewerParent]() {
                    QFile out(probeFile);
                    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                        QTextStream stream(&out);
                        stream << "viewerVisible=" << (viewer->isVisible() ? 1 : 0) << "\n";
                        stream << "viewerGeometry=" << viewer->geometry().x() << ","
                               << viewer->geometry().y() << " " << viewer->width() << "x"
                               << viewer->height() << "\n";
                        stream << "viewerWindowFlags=0x"
                               << QString::number(int(viewer->windowFlags()), 16) << "\n";
                        stream << "viewerIsWindow=" << (viewer->isWindow() ? 1 : 0) << "\n";
                        // 显示位图（架构审查候选 6）：路径入口的大图应当已经被缩到预算内。
                        const QSize display = viewer->displaySize();
                        stream << "viewerHasImage=" << (viewer->hasImage() ? 1 : 0) << "\n";
                        stream << "viewerDisplayPixmap=" << display.width() << "x"
                               << display.height()
                               << " viewerDisplayBudget=" << viewer->displayMaxSide() << "\n";
                        // 候选 08：窗口先出现、位图后到。三个数都是相对构造入口的微秒数。
                        stream << "viewerOpenVisibleUs=" << viewer->openVisibleUs()
                               << " viewerDecodeUs=" << viewer->decodeUs()
                               << " viewerFirstPixmapUs=" << viewer->firstPixmapUs()
                               << " viewerDecodePending=" << (viewer->decodePending() ? 1 : 0)
                               << "\n";
                        stream << "parentVisible="
                               << (viewerParent != nullptr && viewerParent->isVisible() ? 1 : 0)
                               << "\n";
                        stream.flush();
                    }
                    QCoreApplication::exit(0);
                });
            }
            // --viewer-max：上屏后最大化（复现"最大化后残留背景"的路径）
            if (probeArgs.has(QStringLiteral("--viewer-max"))) {
                QTimer::singleShot(1200, viewer,
                                   [viewer]() { viewer->showMaximized(); });
            }
            // --viewer-resize WxH：上屏后改客户区尺寸（复现改变大小时的残影）
            const int viewerResizeArg = int(probeArgs.indexOf(QStringLiteral("--viewer-resize")));
            if (viewerResizeArg >= 0 && viewerResizeArg + 1 < args.size()) {
                const QStringList size = args.at(viewerResizeArg + 1).split(QLatin1Char('x'));
                if (size.size() == 2) {
                    const QSize target(size.at(0).toInt(), size.at(1).toInt());
                    QTimer::singleShot(1200, viewer, [viewer, target]() { viewer->resize(target); });
                }
            }
            // --viewer-zoom <n>：点 n 次放大（负数为缩小），核对缩放链路与 0.2~5.0 上下。
            const int viewerZoomArg = int(probeArgs.indexOf(QStringLiteral("--viewer-zoom")));
            if (viewerZoomArg >= 0 && viewerZoomArg + 1 < args.size()) {
                const int clicks = args.at(viewerZoomArg + 1).toInt();
                QTimer::singleShot(1200, viewer,
                                   [viewer, clicks]() { viewer->debugZoomClicks(clicks); });
            }
            const int dumpViewerArg = int(probeArgs.indexOf(QStringLiteral("--debug-dump-viewer")));
            if (dumpViewerArg >= 0 && dumpViewerArg + 1 < args.size()) {
                const QString dumpFile = args.at(dumpViewerArg + 1);
                const bool alsoGrabbing = probeArgs.has(QStringLiteral("--grab-page"));
                QTimer::singleShot(1800, viewer, [viewer, dumpFile, alsoGrabbing]() {
                    viewer->dumpGeometry(dumpFile);
                    if (!alsoGrabbing) {
                        QCoreApplication::exit(0);
                    }
                });
            }
        }
    return -1;
}

} // namespace probes
} // namespace jiwei
