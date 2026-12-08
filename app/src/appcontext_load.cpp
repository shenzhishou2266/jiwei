// `AppContext::load()`：应用启动装配（与析构分开编译，见 appcontext.cpp 的文件头）。
//
// `MediaCacheStore` 在这里**不装视频解码器**：生产缩略图源是进程外 Shell
// （`ShellThumbnailProvider.cpp`，实现票 13），由 `main.cpp` 在任何窗口 acquire 之前用
// `setDecoder()` 注入。于是只链 `jiwei_app_common` 的测试不会因此拖进 QtMultimedia / Shell。
#include "appcontext.h"

#include "data/DataChange.h"
#include "data/ReportReader.h"
#include "windows/MediaCaches.h"
#include "windows/MediaDecodeGate.h"
#include "windows/MediaPlayback.h"

#include <QCoreApplication>
#include <QString>

#include <memory>

namespace jiwei
{

std::unique_ptr<AppContext> AppContext::load()
{
    auto ctx = std::make_unique<AppContext>();
    // 唯一解码名额：播放模型与抽帧 loader 共用同一份（抽帧线程也持有 shared_ptr，
    // 于是上下文先退出也不会让它碰一个已经析构的 gate）。
    ctx->decodeGate = std::make_shared<media_playback::MediaDecodeGate>();
    ctx->mediaCaches = new MediaCacheStore({}, ctx->decodeGate);
    // 应用级播放模型：**应用寿命**，窗口只拿指针订阅（决定票 07 第 1 条）。起始不建后端
    // （ADR-0082）；真后端的工厂由 main.cpp 在任何窗口之前注入。
    ctx->playback = new media_playback::MediaPlayback;
    ctx->playback->setDecodeGate(ctx->decodeGate);
    ctx->goals = new GoalRepository(ctx.get());
    ctx->stats = new StatsRepository(ctx.get());
    // 报表窗只拿这一层（data/ReportReader.h）：生产 adapter 包着 `stats`，与上下文同寿命。
    ctx->reportReader = new StatsReportReader(*ctx->stats);
    ctx->alarms = new AlarmRepository(ctx.get());
    // 数据目录来自设置（核心已在 DataStoragePath 为空时回落到默认目录）。
    // settings.json 的位置由 Settings 模块解析，这里不再自己拼。
    QString path = Settings::instance().dataStoragePath();
    if (path.isEmpty()) {
        path = qEnvironmentVariable("APPDATA") + QStringLiteral("/积微");
    }
    ctx->watcher = new Watcher;
    // 退出顺序：Windows 的 QFileSystemWatcher 引擎线程必须在事件循环还活着时停掉
    // （`aboutToQuit` 在 `exit()` 里发出，此时循环尚未返回）。否则“关过带视频附件
    // 的分析板之后再退出”会卡在引擎析构的线程 wait 上。
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
                     ctx->watcher, &Watcher::prepareForShutdown);
    // goals.json 的内容指纹：监视器每次报出变化时，它已经算完并保存了新指纹（ADR-0076）。
    // 在这里**先于**任何读者更新 `goalsStamp`，读者随后拿到的就是新指纹，读快照会重新
    // 解析这一代、并让之后的读命中（ADR-0151）。`notifyStale()`（换数据目录）也走这条。
    QObject::connect(ctx->watcher, &Watcher::dataChangedPaths, ctx->watcher,
                     [context = ctx.get()](const QVector<QString> &paths) {
                         if (anyPathChanged(paths, {context->goalsPath})) {
                             context->syncGoalsStamp();
                         }
                     });
    // 监视器是设置失效的**唯一触发器**：settings.json 变了就丢快照（见 data/Settings.h）。
    // 只认 settings.json（ADR-0074）：goals/sessions 的变化与设置快照无关。
    QObject::connect(ctx->watcher, &Watcher::dataChangedPaths, ctx->watcher,
                     [](const QVector<QString> &paths) {
                         if (anyPathChanged(paths, {Settings::filePath()})) {
                             Settings::instance().reload();
                         }
                     });
    // 本进程写完设置后把基线对齐，免得"自己写的那次"被当成外部改动。
    // **只对齐刚写的 settings.json**（ADR-0085）：此前这里调无参 `rebase()`，会连
    // goals.json / sessions.json 一起重读重哈希——拖一次音量滑杆（一次拖动最多约 100 格）
    // 就等于把无关的大文件重算 100 遍。
    Settings::onChanged(ctx->watcher,
                        [watcher = ctx->watcher](const QString &path) { watcher->rebase(path); });
    // 已装配好的设置快照与监视器的基线都对应"切换前"的路径；应用启动时再读一次，
    // 让快照对应到真正的数据目录。
    ctx->setDataPath(path);
    Settings::instance().reload();
    // 起跳：各窗口的 reload 走同一条 dataChanged() 通道，周期 1s。
    ctx->watcher->start();
    return ctx;
}

} // namespace jiwei
