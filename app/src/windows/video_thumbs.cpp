#include "video_thumbs.h"

#include "windows/MediaFacts.h"
#include "windows/VideoThumbnailPolicy.h"

#include <QEventLoop>
#include <QFileInfo>
#include <QMediaPlayer>
#include <QTimer>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>

#include <atomic>

namespace jiwei
{
namespace video_thumbs
{
namespace
{
/// 进程内 Qt 解码被调用了几次（验收用，见头文件）。只增不减。
std::atomic<int> g_decoderCalls{0};
} // namespace

/// "这一帧是不是几乎什么都没画"——**全黑场与全白场都算**。
///
/// 存在的理由：不少视频片头是黑场（淡入）或白场，取到它做缩略图与"没抽到帧"在卡片上几乎
/// 一样没用。遗留解码器命中它时**不立刻收下**，而是再等下一帧；Shell 没有位置控制，命中就
/// 按失败处理（见 `ShellThumbnailProvider.cpp`）。
bool isNearBlack(const QImage &image)
{
    if (image.isNull()) {
        return true;
    }
    const QImage small = image.scaled(16, 16, Qt::IgnoreAspectRatio, Qt::FastTransformation)
                             .convertToFormat(QImage::Format_RGB32);
    qint64 sum = 0;
    qint64 sumSquares = 0;
    const int pixels = small.width() * small.height();
    if (pixels <= 0) {
        return true;
    }
    for (int y = 0; y < small.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            const QRgb pixel = line[x];
            const int luma = (qRed(pixel) * 299 + qGreen(pixel) * 587 + qBlue(pixel) * 114) / 1000;
            sum += luma;
            sumSquares += luma * luma;
        }
    }
    const double mean = double(sum) / pixels;
    const double variance = double(sumSquares) / pixels - mean * mean;
    // 均值贴两头（近黑/近白）且几乎没有起伏 = 一帧纯色，当"没有内容"处理。
    const bool extreme = mean < 16.0 || mean > 239.0;
    return extreme && variance < 400.0;
}

// **遗留/探针路径**（实现票 13）：生产卡片不再调用它，见 `ShellThumbnailProvider.h`。
VideoThumbnail grabVideoThumbnail(const QString &absolutePath)
{
    g_decoderCalls.fetch_add(1, std::memory_order_relaxed);
    // 整段的时限与默认取帧位置（口径见头文件；调用方不传，所以它们是常量而不是参数）
    constexpr int kTimeoutMs = 3000;
    constexpr qint64 kMaxSeekMs = 3000;
    // 首帧是黑场/白场时最多再换两个位置（每次 seek 只走一帧，见头文件）：
    // 3 次定位仍拿不到内容帧，就用最后那张纯色帧兜底。
    constexpr int kBlackFrameRetries = 2;

    VideoThumbnail result;
    result.skipReason = SkipReason::Failed; // 除非走到"拿到帧"那一步
    const QFileInfo fileInfo(absolutePath);
    if (absolutePath.isEmpty() || !fileInfo.exists()) {
        result.note = QStringLiteral("文件不存在");
        return result;
    }
    // **唯一的安全阀**（决定票 03）：只按容器头的像素数，上限 1080p。文件多大不参与判断
    // （84 MB 的 1080p 要出图）；读不出显示尺寸的容器放行，由解码器自己去试。
    // 闸门只在这里——两个调用点不再提前判一次，否则同一个视频在两个窗口会得到两种结论。
    const media_facts::Facts facts = media_facts::probeFacts(absolutePath);
    if (!video_thumbnail_policy::worthDecoding(facts.displaySize)) {
        result.note = QStringLiteral("分辨率超过 1080p，跳过抽帧");
        result.skipReason = SkipReason::OverPixels;
        return result;
    }
    if (facts.durationMs > 0) {
        result.durationMs = facts.durationMs; // 容器头先给一个；解码器报的会覆盖它
    }

    QMediaPlayer player;
    QVideoSink sink;
    result.decoderBuilt = true;
    player.setVideoOutput(&sink);
    // 刻意**不设 QAudioOutput**：抽帧不需要出声（没有音频输出时解码器只出视频轨）。

    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);

    QImage candidate; // 收下但"几乎什么都没画"的那一帧（换位置重试仍失败才用它兜底）
    bool started = false;
    bool timedOut = false;
    int seekAttempt = 0;
    qint64 target = 0;
    QString failure;

    // **装好 → 暂停 → 定位 → 等一帧**（决定票 03 / 研究票 01）：FFmpeg 后端在
    // `PausedState` 下 seek 会强制走一帧，不必 `play()` 一段再等播放时钟。
    const auto seekTo = [&](qint64 positionMs) {
        player.pause();
        player.setPosition(positionMs);
    };
    const auto startPaused = [&]() {
        if (started) {
            return;
        }
        started = true;
        // 时长的 10%、上限 3 秒（取哪一帧的理由见头文件）；时长未知时也定位到 1ms，
        // 否则 `setPosition(0)` 可能不算一次 seek、也就不出帧。
        const qint64 base =
            result.durationMs > 0 ? qBound<qint64>(0, result.durationMs / 10, kMaxSeekMs) : 0;
        target = base > 0 ? base : 1;
        seekTo(target);
    };
    const auto finish = [&loop]() { loop.quit(); };

    QObject::connect(&deadline, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        finish();
    });
    QObject::connect(&player, &QMediaPlayer::durationChanged, &loop, [&](qint64 ms) {
        if (ms > 0) {
            result.durationMs = ms;
        }
        startPaused();
    });
    QObject::connect(&player, &QMediaPlayer::mediaStatusChanged, &loop,
                     [&](QMediaPlayer::MediaStatus status) {
                         if (status == QMediaPlayer::LoadedMedia
                             || status == QMediaPlayer::BufferedMedia) {
                             // 晚一拍再开始：LoadedMedia 那一拍后端还没完全就绪（实测 6.9.3
                             // 的 FFmpeg 后端此时 seek 可能不出帧），下一拍才稳。
                             QTimer::singleShot(0, &loop, startPaused);
                             return;
                         }
                         if (status == QMediaPlayer::InvalidMedia) {
                             failure = QStringLiteral("这个后端打不开它");
                             finish();
                             return;
                         }
                         if (status == QMediaPlayer::EndOfMedia && result.frame.isNull()) {
                             // 放完了还没收到帧：等下一拍也不会有，直接收尾
                             finish();
                         }
                     });
    QObject::connect(&player, &QMediaPlayer::errorOccurred, &loop,
                     [&](QMediaPlayer::Error, const QString &message) {
                         failure = message.isEmpty() ? QStringLiteral("解码失败") : message;
                         finish();
                     });
    QObject::connect(&sink, &QVideoSink::videoFrameChanged, &loop, [&](const QVideoFrame &frame) {
        if (!frame.isValid() || !result.frame.isNull()) {
            return;
        }
        const QImage image = frame.toImage();
        if (image.isNull()) {
            return;
        }
        ++result.framesDelivered; // 探针口径：正常视频这里应当只 +1
        if (isNearBlack(image)) {
            candidate = image; // 先记着；换一个位置再要一帧，最多 kBlackFrameRetries 次
            if (seekAttempt < kBlackFrameRetries) {
                ++seekAttempt;
                const qint64 step = result.durationMs > 0
                                        ? qMax<qint64>(1000, result.durationMs / 10)
                                        : 1000;
                const qint64 last = result.durationMs > 0
                                        ? qMax<qint64>(1, result.durationMs - 200)
                                        : target + step;
                qint64 next = qMin(target + step, last);
                if (next == target) {
                    next = last; // 已经贴着末尾：宁可再试一次同一个末尾，也不停在黑场
                }
                if (next != target) {
                    target = next;
                    // 在帧回调里直接 seek 可能重入解码器：排到下一拍再定位。
                    QTimer::singleShot(0, &loop, [&]() { seekTo(target); });
                    return;
                }
            }
            finish(); // 换位置也不行：用这张纯色帧兜底（比"图标"更接近原样）
            return;
        }
        result.frame = image;
        finish();
    });

    deadline.start(kTimeoutMs);
    player.setSource(QUrl::fromLocalFile(absolutePath));
    // 这个局部事件循环**只跑在抽帧线程上**（ADR-0084）：UI 线程的 `paintEvent` 只发请求、
    // 不调用本函数，所以这里不需要（也不该）排除用户输入——那个线程上根本没有窗口输入。
    // 卡片第一次绘制画的是占位（图标 + 时长），帧回来后由回调让那一格 `update()`。
    loop.exec();
    player.stop();

    if (result.frame.isNull() && !candidate.isNull()) {
        result.frame = candidate; // 兜底：确实是这一帧（黑场），但比"图标"更接近原样
        result.note = QStringLiteral("只拿到接近纯色的帧");
    }
    if (result.frame.isNull() && failure.isEmpty()) {
        failure = timedOut ? QStringLiteral("超时（解码器没有给出帧）")
                           : QStringLiteral("没有拿到帧");
    }
    if (result.frame.isNull()) {
        result.skipReason = SkipReason::Failed;
        result.note = failure;
    } else {
        result.skipReason = SkipReason::Ok;
    }
    return result;
}

int qtDecoderCallCount()
{
    return g_decoderCalls.load(std::memory_order_relaxed);
}

} // namespace video_thumbs
} // namespace jiwei
