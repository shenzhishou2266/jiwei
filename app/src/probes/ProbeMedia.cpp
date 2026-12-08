#include "probes/ProbeMedia.h"

#include "probes/RunContext.h"

#include "probes/ProbeArgs.h"
#include "probes/ProbeReport.h" // writeProbeReport
#include "probes/ProcessMemory.h"

#include "audio/AudioService.h"    // 预设名 → 实际文件路径
#include "data/Settings.h"
#include "data/SettingsText.h"    // 槽位 / 预设 / 出厂文件表
#include "data/SoundSources.h"    // 一份设置现在会响什么
#include "durationtext.h"         // formatMediaTime：时长文案
#include "windows/ImageThumbnailMemo.h"
#include "windows/MediaCaches.h"
#include "windows/MediaFactsMemo.h"
#include "windows/ShellThumbnailProvider.h" // 生产缩略图源（进程外 Shell）
#include "windows/VideoThumbnailMemo.h"
#include "windows/video_thumbs.h" // 遗留的进程内抽帧（对照/单测）

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>

#include <algorithm>
#include <cstdio>

namespace jiwei
{
namespace probes
{
namespace
{

int runSoundSlots(const QStringList &, const ProbeArgs &)
{
    const QString sourcesText = Settings::instance().soundSourcesText();
    const QString presetName = Settings::instance().notificationSoundName();
    const auto fileExists = [](const QString &fileName) {
        return QFileInfo::exists(AudioService::instance().audioFilePath(fileName));
    };
    // **一份计划问到底**（ADR-0025）：解析、身份、映射、存在性回落都在这个对象里面。
    const SoundSources sounds = SoundSources::fromText(sourcesText, presetName, fileExists);

    const auto line = [](const QString &text) {
        fprintf(stdout, "%s\n", text.toUtf8().constData());
    };
    line(QStringLiteral("audioDir=%1")
             .arg(QCoreApplication::applicationDirPath() + QStringLiteral("/Resources/audio")));
    line(QStringLiteral("SoundSources=%1")
             .arg(sourcesText.split(QLatin1Char('\n')).join(QStringLiteral(" | "))));
    line(QStringLiteral("NotificationSoundName=%1（计时槽预设，归一后 %2）")
             .arg(presetName, normalizedSoundPresetName(presetName)));

    // 三个预设各指向哪个文件（ADR-0023）：界面按钮选的是预设，这里能看出它实际是哪一声。
    for (const QString &name : notificationSoundNames()) {
        const QString shipped = factorySoundFile(name);
        const QString shippedPath = AudioService::instance().audioFilePath(shipped);
        const QString mapped = sounds.mappedFile(name);
        if (mapped.isEmpty()) {
            line(QStringLiteral("preset %1 mapped=-（用出厂文件） path=%2 exists=%3")
                     .arg(name.leftJustified(4), shippedPath,
                          QFileInfo::exists(shippedPath) ? QStringLiteral("1")
                                                         : QStringLiteral("0")));
            continue;
        }
        const QString mappedPath = AudioService::instance().audioFilePath(mapped);
        const bool exists = QFileInfo::exists(mappedPath);
        line(QStringLiteral("preset %1 mapped=%2 path=%3 exists=%4 plays=%5")
                 .arg(name.leftJustified(4), mapped, mappedPath,
                      exists ? QStringLiteral("1") : QStringLiteral("0"),
                      exists ? mapped
                             : QStringLiteral("%1（出厂文件，配的那个不在）").arg(shipped)));
    }

    // 逐槽打印"写的值 / 实际会响哪个文件"——最终结论就是 `sounds.target(slot)`，
    // 与真正播放、试听**同一个** module（ADR-0024/0025）。
    for (SoundSlot slot : allSoundSlots()) {
        // 计时槽没有磁盘名字（不在 `SoundSources` 里），探针这里给它一个显示名
        const QString label = slot == SoundSlot::Timer ? QStringLiteral("timer") : soundSlotKey(slot);
        const SoundSource source = sounds.written(slot);
        QString written;
        switch (source.kind) {
        case SoundSource::Kind::Default:
            written = QStringLiteral("default");
            break;
        case SoundSource::Kind::None:
            written = QStringLiteral("none");
            break;
        case SoundSource::Kind::File:
            written = QStringLiteral("file:%1").arg(source.fileName);
            break;
        }

        const SoundTarget target = sounds.target(slot);
        if (target.isSilent()) {
            line(QStringLiteral("%1 written=%2 plays=silent（身份=%3）")
                     .arg(label.leftJustified(10), written,
                          target.presetName.isEmpty() ? QStringLiteral("无") : target.presetName));
            continue;
        }
        const QString path = AudioService::instance().audioFilePath(target.fileName);
        const bool fellBack = !source.fileName.isEmpty() && source.fileName != target.fileName;
        line(QStringLiteral("%1 written=%2 path=%3 exists=%4 plays=%5")
                 .arg(label.leftJustified(10))
                 .arg(written)
                 .arg(path)
                 .arg(QFileInfo::exists(path) ? QStringLiteral("1") : QStringLiteral("0"))
                 .arg(fellBack ? QStringLiteral("%1（身份 %2 的出厂文件：配的那个不在）")
                                     .arg(target.fileName, target.presetName)
                               : target.fileName));
    }
    fflush(stdout);
    return 0;
}

int runShellThumb(const QStringList &args, const ProbeArgs &probeArgs)
{
    const int shellThumbArg = probeArgs.indexOf(QStringLiteral("--probe-shell-thumb"));
    if (shellThumbArg < 0 || shellThumbArg + 1 >= args.size()) {
        return -1;
    }
    const QString videoPath = args.at(shellThumbArg + 1);
    const QString framePng =
        (shellThumbArg + 2 < args.size() && !args.at(shellThumbArg + 2).startsWith(QLatin1Char('-')))
            ? args.at(shellThumbArg + 2)
            : QString();
    const shell_thumbs::Result result = shell_thumbs::grabShellThumbnailDetailed(videoPath);
    const video_thumbs::VideoThumbnail &thumbnail = result.thumbnail;
    fprintf(stdout, "file=%s exists=%d\n", videoPath.toUtf8().constData(),
            QFileInfo::exists(videoPath) ? 1 : 0);
    fprintf(stdout, "durationMs=%lld\n", static_cast<long long>(thumbnail.durationMs));
    fprintf(stdout, "durationText=%s\n",
            formatMediaTime(thumbnail.durationMs).toUtf8().constData());
    fprintf(stdout, "badge=%s\n", formatMediaTime(thumbnail.durationMs).toUtf8().constData());
    fprintf(stdout, "frameOk=%d frame=%dx%d\n", thumbnail.hasFrame() ? 1 : 0,
            thumbnail.frame.width(), thumbnail.frame.height());
    // Shell 只给 `ok` / `failed`；`overPixels` 是遗留像素闸门的结论（见 ticket 03 修订）。
    fprintf(stdout, "skipReason=%s nearBlack=%d bitmap=%dx%d\n",
            video_thumbs::skipReasonText(thumbnail.skipReason).toUtf8().constData(),
            result.nearBlack ? 1 : 0, result.bitmapWidth, result.bitmapHeight);
    fprintf(stdout, "createHr=0x%08lX createMs=%lld getImageHr=0x%08lX getImageMs=%lld\n",
            static_cast<unsigned long>(result.createHr), static_cast<long long>(result.createMs),
            static_cast<unsigned long>(result.getImageHr), static_cast<long long>(result.getImageMs));
    // 生产路径的进程内 Qt 解码数（这条探针本身不走 Qt；用来证明"Shell 源没有回落"）。
    fprintf(stdout, "qtDecodes=%d decoderBuilt=%d\n", video_thumbs::qtDecoderCallCount(),
            thumbnail.decoderBuilt ? 1 : 0);
    fprintf(stdout, "note=%s\n", thumbnail.note.toUtf8().constData());
    if (!framePng.isEmpty() && thumbnail.hasFrame()) {
        const bool saved = thumbnail.frame.save(framePng);
        fprintf(stdout, "wroteFrame=%s saved=%d\n", framePng.toUtf8().constData(), saved ? 1 : 0);
    }
    fflush(stdout);
    return 0;
}

int runVideoThumb(const QStringList &args, const ProbeArgs &probeArgs)
{
    const int videoThumbArg = probeArgs.indexOf(QStringLiteral("--probe-video-thumb"));
    if (videoThumbArg < 0 || videoThumbArg + 1 >= args.size()) {
        return -1;
    }
    const QString videoPath = args.at(videoThumbArg + 1);
    const QString framePng =
        (videoThumbArg + 2 < args.size() && !args.at(videoThumbArg + 2).startsWith(QLatin1Char('-')))
            ? args.at(videoThumbArg + 2)
            : QString();
    const video_thumbs::VideoThumbnail thumbnail = video_thumbs::grabVideoThumbnail(videoPath);
    fprintf(stdout, "file=%s exists=%d\n", videoPath.toUtf8().constData(),
            QFileInfo::exists(videoPath) ? 1 : 0);
    fprintf(stdout, "durationMs=%lld\n", static_cast<long long>(thumbnail.durationMs));
    fprintf(stdout, "durationText=%s\n",
            formatMediaTime(thumbnail.durationMs).toUtf8().constData());
    fprintf(stdout, "badge=%s\n", formatMediaTime(thumbnail.durationMs).toUtf8().constData());
    fprintf(stdout, "frameOk=%d frame=%dx%d\n", thumbnail.hasFrame() ? 1 : 0,
            thumbnail.frame.width(), thumbnail.frame.height());
    // 决定票 03 的探针口径：`ok` / `overPixels`（连解码器都没建）/ `failed`；
    // `frames=` 用来确认 `pause()` + `setPosition()` 真的"一帧就停"（正常视频应为 1）。
    fprintf(stdout, "skipReason=%s frames=%d decoderBuilt=%d\n",
            video_thumbs::skipReasonText(thumbnail.skipReason).toUtf8().constData(),
            thumbnail.framesDelivered, thumbnail.decoderBuilt ? 1 : 0);
    fprintf(stdout, "qtDecodes=%d\n", video_thumbs::qtDecoderCallCount());
    fprintf(stdout, "note=%s\n", thumbnail.note.toUtf8().constData());
    if (!framePng.isEmpty() && thumbnail.hasFrame()) {
        const bool saved = thumbnail.frame.save(framePng);
        fprintf(stdout, "wroteFrame=%s saved=%d\n", framePng.toUtf8().constData(), saved ? 1 : 0);
    }
    fflush(stdout);
    return 0;
}

int runMediaBudget(const QStringList &args, const ProbeArgs &probeArgs)
{
    const int mediaBudgetArg = probeArgs.indexOf(QStringLiteral("--debug-media-cache-budget"));
    if (mediaBudgetArg < 0 || mediaBudgetArg + 1 >= args.size()) {
        return -1;
    }
    const QString report = args.at(mediaBudgetArg + 1);
    const int modeArg = probeArgs.indexOf(QStringLiteral("--media-cache-mode"));
    const QString mode =
        (modeArg >= 0 && modeArg + 1 < args.size()) ? args.at(modeArg + 1)
                                                    : QStringLiteral("shared");

    const QString mediaDir = QDir::tempPath() + QStringLiteral("/jiwei-media-budget-fixture");
    QDir(mediaDir).removeRecursively();
    QDir().mkpath(mediaDir);

    constexpr int kImages = 700; // 700 × 160×120×4 ≈ 53.8 MB：超过一份 48 MB 的上限
    constexpr int kVideos = 220; // 220 × 360×202×4 ≈ 63.9 MB：也超过一份 48 MB
    QStringList imagePaths;
    imagePaths.reserve(kImages);
    for (int i = 0; i < kImages; ++i) {
        const QString path = mediaDir + QStringLiteral("/pic-%1.png").arg(i);
        QImage image(400, 300, QImage::Format_RGB32);
        image.fill(QColor(40 + (i * 7) % 200, 90, 160));
        if (image.save(path, "PNG")) {
            imagePaths.append(path);
        }
    }

    const auto fakeVideo = [](const QString &) {
        video_thumbs::VideoThumbnail out;
        out.durationMs = 1000;
        out.frame = QImage(1920, 1080, QImage::Format_RGB32);
        out.frame.fill(Qt::black);
        return out;
    };

    qsizetype imageBytes = 0;
    qsizetype videoBytes = 0;
    qsizetype usedBytes = 0;
    qsizetype budgetBytes = MediaBudget::kDefaultMaxBytes;
    qsizetype imageEntries = 0;
    qsizetype videoEntries = 0;
    // **在缓存还活着的时候取内存**：两份备忘是这一支的局部对象，出了作用域就析构。
    // 之后再取只会读到基线（那会把"各自封顶"误报成更省）。
    probes::ProcessMemorySnapshot memory;

    if (mode == QLatin1String("separate")) {
        // 改动前的内存形状：两份备忘各有一本 48 MB 的账（`ImageThumbnailMemo` /
        // `VideoThumbnailMemo` 的默认构造）。总上界因此是 96 MB。
        ImageThumbnailMemo images;
        VideoThumbnailMemo videos(fakeVideo);
        const int rounds = std::max(kImages, kVideos);
        for (int i = 0; i < rounds; ++i) {
            if (i < imagePaths.size()) {
                images.get(imagePaths.at(i), QSize(180, 120));
            }
            if (i < kVideos) {
                videos.get(QStringLiteral("clip-%1.mp4").arg(i));
            }
        }
        imageBytes = images.usedBytes();
        videoBytes = videos.usedBytes();
        usedBytes = imageBytes + videoBytes;
        budgetBytes = 2 * MediaBudget::kDefaultMaxBytes;
        imageEntries = images.entryCount();
        videoEntries = videos.entryCount();
        memory = probes::processMemorySnapshot();
    } else {
        // 改动后：三份备忘共用同一本 48 MB 的账。
        MediaCaches caches(fakeVideo);
        const int rounds = std::max(kImages, kVideos);
        for (int i = 0; i < rounds; ++i) {
            if (i < imagePaths.size()) {
                caches.images.get(imagePaths.at(i), QSize(180, 120));
            }
            if (i < kVideos) {
                caches.videos.get(QStringLiteral("clip-%1.mp4").arg(i));
            }
        }
        caches.facts.get(mediaDir + QStringLiteral("/missing.m4a")); // 容器头也记一。
        imageBytes = caches.images.usedBytes();
        videoBytes = caches.videos.usedBytes();
        usedBytes = caches.usedBytes();
        budgetBytes = caches.maxBytes();
        imageEntries = caches.images.entryCount();
        videoEntries = caches.videos.entryCount();
        memory = probes::processMemorySnapshot();
    }

    QDir(mediaDir).removeRecursively();
    QStringList fields;
    fields << QStringLiteral("mode=%1").arg(mode);
    fields += probes::processMemoryFields(memory);
    fields << QStringLiteral("budgetBytes=%1").arg(qint64(budgetBytes))
           << QStringLiteral("imageBytes=%1").arg(qint64(imageBytes))
           << QStringLiteral("videoBytes=%1").arg(qint64(videoBytes))
           << QStringLiteral("usedBytes=%1").arg(qint64(usedBytes))
           << QStringLiteral("imageEntries=%1").arg(qint64(imageEntries))
           << QStringLiteral("videoEntries=%1").arg(qint64(videoEntries));
    writeProbeReport(report, {fields.join(QLatin1Char(' '))});
    fflush(stdout);
    return 0;
}

struct Route
{
    const char *flag;
    int (*run)(const QStringList &, const ProbeArgs &);
};

/// 一行一个 flag：加一条媒体探针 = 加一行，不再往 `runProbes` 里塞一个 if。
constexpr Route kRoutes[] = {
    {"--probe-sound-slots", &runSoundSlots},
    {"--probe-shell-thumb", &runShellThumb},
    {"--probe-video-thumb", &runVideoThumb},
    {"--debug-media-cache-budget", &runMediaBudget},
};

} // namespace

int runMediaProbes(RunContext &ctx)
{
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;

    for (const Route &route : kRoutes) {
        if (!probeArgs.has(QString::fromLatin1(route.flag))) {
            continue;
        }
        const int result = route.run(args, probeArgs);
        if (result >= 0) {
            return result;
        }
    }
    return -1;
}

} // namespace probes
} // namespace jiwei
