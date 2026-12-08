// 视频抽帧备忘（`windows/VideoThumbnailMemo.h`，架构审查候选 1）的测试。
//
// 真解码器（QtMultimedia）不进单测——所以"抽那一帧"这一步由调用方**注入**：这里注入一个假的，
// 于是三件静默的事直接断言得到：
//
//   1. **存进备忘的是缩略图，不是整帧**。1080p 一帧 ≈ 8 MB，按条数封顶 128 那是约 1 GB；
//      备忘只该留"卡片上画得出来的那一档"（最长边 ≤ `thumbnailMaxSide()`），于是同样的
//      条数下内存降两个数量级。这一条钉住的是"备忘存的单位"，不是"解没解"。
//   2. **按字节封顶，不按条数**。一张缩略图占多少内存取决于它自己，与"解过几张"无关
//      （图片那一份 `ImageThumbnailMemo` 记的是同一条账）；满了先淘汰最久没用的。
//   3. **抽不出帧也记着**。「损坏 / 只有音轨 / 后端不认」这一档每问一次都重开一次解码器
//      会把卡片构建拖住——记住这个"没有"，与 `ImageThumbnailMemo` 记住失效尺寸同一条。
//
// 假解码器同时记"真解了几次"，所以"同一个路径只解一次"这条判据是**可观察**的
// （不是内部计数给内部看）：抽完缓存还在手时，文件删掉也照样答得出来。
#include "windows/VideoThumbnailMemo.h"

#include <QElapsedTimer>
#include <QImage>
#include <QSemaphore>
#include <QSize>
#include <QString>
#include <QThread>
#include <QVector>
#include <QtTest>

#include <atomic>
#include <functional>
#include <memory>

using namespace jiwei;

namespace
{

/// 假抽帧器：给一个固定尺寸的位图 + 一个时长，并记下"真解了几次"。
struct FakeDecoder
{
    QSize frameSize;
    qint64 durationMs = 1000;
    int calls = 0;

    std::function<video_thumbs::VideoThumbnail(const QString &)> fn()
    {
        return [this](const QString &) {
            ++calls;
            video_thumbs::VideoThumbnail out;
            out.durationMs = durationMs;
            if (frameSize.isValid()) {
                out.frame = QImage(frameSize, QImage::Format_RGB32);
                out.frame.fill(Qt::black);
            }
            return out;
        };
    }
};

/// "永远不自己返回"的假抽帧器：worker 会停在 `release` 上，直到测试放行。
///
/// 用它量的是**请求方有没有等它**：`request()` / `VideoThumb::grab()` 必须在 worker
/// 还卡在解码里时立刻返回。带上限（`tryAcquire` 5 秒）是为了失败时测试也能收尾，
/// 不把线程永远挂住。
struct GatedDecoder
{
    QSize frameSize;
    qint64 durationMs = 1000;
    QSemaphore release;
    std::atomic<int> calls{0};

    std::function<video_thumbs::VideoThumbnail(const QString &)> fn()
    {
        return [this](const QString &) {
            calls.fetch_add(1);
            release.tryAcquire(1, 5000); // 测试放行之前一直"解着"
            video_thumbs::VideoThumbnail out;
            out.durationMs = durationMs;
            if (frameSize.isValid()) {
                out.frame = QImage(frameSize, QImage::Format_RGB32);
                out.frame.fill(Qt::black);
            }
            return out;
        };
    }
};

} // namespace

class VideoThumbnailMemoTest : public QObject
{
    Q_OBJECT

private slots:
    /// 备忘留的是**缩略图**：一帧 1080p 进来，回来的最长边不超过 `thumbnailMaxSide()`，
    /// 而且就是"整帧按 KeepAspectRatio 缩到那个方框里"的尺寸（比例不变，画出来不会变形）。
    void storesAThumbnailNotTheFullFrame()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(1920, 1080);
        VideoThumbnailMemo memo(decoder.fn());

        const video_thumbs::VideoThumbnail thumbnail = memo.get(QStringLiteral("D:/media/big.mp4"));
        QVERIFY(thumbnail.hasFrame());
        const int maxSide = VideoThumbnailMemo::kThumbnailMaxSide;
        QVERIFY2(thumbnail.frame.width() <= maxSide && thumbnail.frame.height() <= maxSide,
                 "备忘里那一帧必须是缩略图那一档");
        const QSize expected =
            QImage(QSize(1920, 1080), QImage::Format_RGB32)
                .scaled(maxSide, maxSide, Qt::KeepAspectRatio)
                .size();
        QCOMPARE(thumbnail.frame.size(), expected);
        // 时长是容器头报的那个数，与缩略图那一步无关（角标照旧写得出）。
        QCOMPARE(thumbnail.durationMs, qint64(1000));
    }

    /// 已经比缩略图还小的帧**不放大**（放大只会多占内存、画出来还更糊）。
    void smallFramesAreKeptAsIs()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(320, 240);
        VideoThumbnailMemo memo(decoder.fn());

        const QImage frame = memo.get(QStringLiteral("small.mp4")).frame;
        QCOMPARE(frame.size(), QSize(320, 240));
    }

    /// **同一个路径只解一次**：第二次问命中备忘，假解码器的计数不动。
    void samePathIsDecodedOnce()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(1920, 1080);
        VideoThumbnailMemo memo(decoder.fn());

        memo.get(QStringLiteral("a.mp4"));
        memo.get(QStringLiteral("a.mp4"));
        memo.get(QStringLiteral("a.mp4"));
        QCOMPARE(decoder.calls, 1);

        memo.get(QStringLiteral("b.mp4"));
        QCOMPARE(decoder.calls, 2);
    }

    /// **抽不出帧也记着**：损坏文件不会每问一次就重开一次解码器；时长照旧交回
    /// （那一档是"图标 + 时长"，挂载不受影响）。
    void failedDecodeIsRemembered()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(); // 抽不出帧
        decoder.durationMs = 3000;
        VideoThumbnailMemo memo(decoder.fn());

        const video_thumbs::VideoThumbnail first = memo.get(QStringLiteral("broken.mp4"));
        const video_thumbs::VideoThumbnail second = memo.get(QStringLiteral("broken.mp4"));
        QVERIFY(!first.hasFrame());
        QVERIFY(!second.hasFrame());
        QCOMPARE(second.durationMs, qint64(3000));
        QCOMPARE(decoder.calls, 1);
    }

    /// **额度按字节算，不按条数**：塞满很多条之后，占用不超过上限，且最久没用的那条被淘汰
    /// （再问它就得重解一次）。
    void budgetIsBytesAndEvictsTheLeastRecentlyUsed()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(1920, 1080); // 缩略图后约 0.3 MB 一条
        VideoThumbnailMemo memo(decoder.fn());

        const int count = 250; // 250 × 0.3 MB 远超 48 MB 的额度
        QVector<QString> paths;
        paths.reserve(count);
        for (int i = 0; i < count; ++i) {
            paths.append(QStringLiteral("clip-%1.mp4").arg(i));
            memo.get(paths.last());
        }
        QCOMPARE(decoder.calls, count);
        QVERIFY2(memo.usedBytes() <= VideoThumbnailMemo::kMaxBytes, "占用不得超过字节上限");
        QVERIFY2(memo.entryCount() < count, "按字节算就一定会淘汰，条数攒不到 250");

        // 最久没用的第一条已经被淘汰：再问它要重解（计数 +1）。
        memo.get(paths.first());
        QCOMPARE(decoder.calls, count + 1);
        // 最后一条还在手上：不再解（计数不动）。
        memo.get(paths.last());
        QCOMPARE(decoder.calls, count + 1);
    }

    /// **共享账本可以比 48 MB 小，且先淘汰最久没用的**（ADR-0087）：单测不真塞 48 MB，
    /// 把上界压到两张半，验证"按字节生效 / 中间用过又放下的那条先走"。
    void sharedBudgetEvictsTheLeastRecentlyUsed()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(320, 240); // 未超过 360，原样存；一张 307200 字节
        MediaBudget budget;
        VideoThumbnailMemo memo(decoder.fn(), &budget);

        memo.get(QStringLiteral("a.mp4"));
        const qsizetype oneThumb = memo.usedBytes();
        QVERIFY(oneThumb > 0);
        budget.setMaxBytes(oneThumb * 2 + oneThumb / 2);

        memo.get(QStringLiteral("b.mp4"));
        memo.get(QStringLiteral("a.mp4")); // A 刚用过 → B 变成最久没用
        memo.get(QStringLiteral("c.mp4"));
        QVERIFY2(memo.usedBytes() <= budget.maxBytes(), "占用不得超过共享账本的上界");
        QCOMPARE(decoder.calls, 3);

        memo.get(QStringLiteral("b.mp4")); // B 被淘汰：重解一次（它回来时又会挤出当时最久的那条）
        QCOMPARE(decoder.calls, 4);
        QVERIFY2(memo.usedBytes() <= budget.maxBytes(), "重解之后仍不得超过上界");
    }

    /// 空路径没有"备忘"可言（也不会真解），直接透过去。
    void emptyPathPassesThroughWithoutMemoising()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(320, 240);
        VideoThumbnailMemo memo(decoder.fn());

        memo.get(QString());
        memo.get(QString());
        QCOMPARE(decoder.calls, 2);
        QCOMPARE(memo.entryCount(), 0);
    }

    /// **异步请求不阻塞调用方**（ADR-0084）：解码器卡在 worker 里时 `request()` 立刻返回，
    /// 帧回来之后回调在**调用方线程（UI 线程）**上执行一次。
    void requestReturnsBeforeTheDecoderDoes()
    {
        GatedDecoder decoder;
        decoder.frameSize = QSize(640, 360);
        VideoThumbnailMemo memo(decoder.fn());

        QThread *const callerThread = QThread::currentThread();
        QImage received;
        QThread *callbackThread = nullptr;
        int calls = 0;
        QElapsedTimer timer;
        timer.start();
        const quint64 token = memo.request(QStringLiteral("slow.mp4"),
                                          [&](const video_thumbs::VideoThumbnail &thumbnail) {
                                              ++calls;
                                              callbackThread = QThread::currentThread();
                                              received = thumbnail.frame;
                                          });
        const qint64 requestMicros = timer.nsecsElapsed() / 1000;
        QVERIFY2(token != 0, "第一次请求应该排队");
        QVERIFY2(requestMicros < 100000, "request() 不得等解码器（这里给 100ms 余量）");
        QCOMPARE(calls, 0);

        QTRY_COMPARE_WITH_TIMEOUT(decoder.calls.load(), 1, 3000); // worker 真的开始解了
        QCOMPARE(calls, 0);                                      // 但它还没放行：回调不能先到
        QVERIFY(memo.busy());

        decoder.release.release();
        QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 3000);
        QCOMPARE(callbackThread, callerThread);
        QVERIFY(!received.isNull());
        QVERIFY(!memo.busy());
    }

    /// **视频播放占着唯一解码名额时，抽帧不开始新解码**（决定票 07 / 04）：
    /// 请求照样排队（UI 线程不阻塞），停播之后自动继续。
    void thumbnailWaitsWhileVideoPlaybackHoldsTheOnlyDecodeSlot()
    {
        auto gate = std::make_shared<media_playback::MediaDecodeGate>();
        gate->setPlaybackActive(true);
        GatedDecoder decoder;
        decoder.frameSize = QSize(320, 180);
        VideoThumbnailMemo memo(decoder.fn(), nullptr, gate);

        int calls = 0;
        memo.request(QStringLiteral("blocked.mp4"),
                     [&](const video_thumbs::VideoThumbnail &) { ++calls; });
        QTest::qWait(300);
        QCOMPARE(decoder.calls.load(), 0); // 名额被播放占着：一次都没开始解
        QVERIFY(memo.busy());
        QVERIFY(gate->waitingThumbnails() > 0);

        gate->setPlaybackActive(false); // 停播 / 清 source
        QTRY_COMPARE_WITH_TIMEOUT(decoder.calls.load(), 1, 3000);
        decoder.release.release();
        QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 3000);
    }

    /// **同一路径的并发请求只解一次**：两个订阅者共享一次解码，各自都收到那一帧。
    void samePathInFlightIsDecodedOnce()
    {
        GatedDecoder decoder;
        decoder.frameSize = QSize(320, 180);
        VideoThumbnailMemo memo(decoder.fn());

        int first = 0;
        int second = 0;
        memo.request(QStringLiteral("same.mp4"), [&](const video_thumbs::VideoThumbnail &) { ++first; });
        memo.request(QStringLiteral("same.mp4"), [&](const video_thumbs::VideoThumbnail &) { ++second; });

        QTRY_COMPARE_WITH_TIMEOUT(decoder.calls.load(), 1, 3000);
        QCOMPARE(first + second, 0);
        decoder.release.release();
        QTRY_COMPARE_WITH_TIMEOUT(first, 1, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(second, 1, 3000);
        QCOMPARE(decoder.calls.load(), 1);
    }

    /// **取消只摘自己的回调**：帧照样回来并记进备忘（失败也记），但已经走掉的那个控件
    /// 不会被回调碰到；下一次请求同一路径命中备忘，不再开解码器。
    void cancelDropsTheCallbackButKeepsTheMemo()
    {
        GatedDecoder decoder;
        decoder.frameSize = QSize(320, 180);
        VideoThumbnailMemo memo(decoder.fn());

        bool delivered = false;
        const quint64 token = memo.request(QStringLiteral("cancelled.mp4"),
                                           [&](const video_thumbs::VideoThumbnail &) {
                                               delivered = true;
                                           });
        QTRY_COMPARE_WITH_TIMEOUT(decoder.calls.load(), 1, 3000);
        memo.cancel(token);
        decoder.release.release();

        QTRY_VERIFY_WITH_TIMEOUT(!memo.busy(), 3000);
        QTest::qWait(50); // 给可能投递错的那一帧一个到达的机会
        QVERIFY2(!delivered, "取消之后回调不得再被执行");

        bool again = false;
        memo.request(QStringLiteral("cancelled.mp4"),
                     [&](const video_thumbs::VideoThumbnail &) { again = true; });
        QVERIFY2(again, "命中备忘应当当场回调");
        QCOMPARE(decoder.calls.load(), 1); // 没再开解码器
    }

    /// **抽不出帧也记着（异步同一条）**：第二次请求命中备忘，不重开解码器。
    void failedAsyncDecodeIsRemembered()
    {
        GatedDecoder decoder;
        decoder.frameSize = QSize(); // 抽不出帧
        decoder.durationMs = 3000;
        VideoThumbnailMemo memo(decoder.fn());

        int calls = 0;
        bool hasFrame = true;
        memo.request(QStringLiteral("broken.mp4"), [&](const video_thumbs::VideoThumbnail &t) {
            ++calls;
            hasFrame = t.hasFrame();
        });
        QTRY_COMPARE_WITH_TIMEOUT(decoder.calls.load(), 1, 3000);
        decoder.release.release();
        QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 3000);
        QVERIFY(!hasFrame);
        QCOMPARE(memo.entryCount(), 1);

        bool again = false;
        memo.request(QStringLiteral("broken.mp4"),
                     [&](const video_thumbs::VideoThumbnail &) { again = true; });
        QVERIFY(again);
        QCOMPARE(decoder.calls.load(), 1);
    }

    /// 空路径的异步请求同样没有"备忘"可言：当场回调、不排解码器。
    void emptyPathAsyncPassesThrough()
    {
        FakeDecoder decoder;
        decoder.frameSize = QSize(320, 240);
        VideoThumbnailMemo memo(decoder.fn());

        bool called = false;
        const quint64 token = memo.request(QString(), [&](const video_thumbs::VideoThumbnail &) {
            called = true;
        });
        QCOMPARE(token, quint64(0));
        QVERIFY(called);
        QCOMPARE(decoder.calls, 0);
        QVERIFY(!memo.busy());
    }
};

QTEST_MAIN(VideoThumbnailMemoTest)
#include "VideoThumbnailMemoTest.moc"
