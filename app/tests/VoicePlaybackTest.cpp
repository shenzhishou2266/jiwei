// 媒体播放**模型**（`windows/MediaPlayback.h`，决定票 04 / 07）的测试。
//
// 这一票要害在"**当前在响的是谁只有一个出处**"：一个模型、一个后端、一个 id 空间，
// 语音与视频共用；"同一时间只有一条在响"不再靠窗口之间互相停（`LiveInstances` 的互停循环
// 已退役），而是结构上只有一个实例。模型住在 `AppContext`，窗口只订阅、只记 owner。
//
// 这一层用一个**假后端**钉住判定：换条停前一条、owner 关窗才停、停播清 source、暂停/拖动
// 不清、同一条续播不重新 load、视频占唯一解码名额、旧事件不写坏当前条。真解码器另有一条
// 测试（`VoicePlayerBackendTest`）。
#include "windows/MediaPlayback.h"

#include <QSignalSpy>
#include <QTest>

using namespace jiwei;

namespace
{

/// 假后端：把"谁被 load 了、谁在放、定位到哪、有没有 source、画面宿主是谁"记下来，并允许
/// 测试**手动**推事件（真后端的事件来自解码器，时机不受测试控制）。
class FakeBackend : public media_playback::MediaBackend
{
public:
    void load(const QString &id, const QString &path, media_playback::MediaKind kind) override
    {
        loaded << id;
        paths << path;
        kinds << kind;
        loadedId = id;
        sourceLoaded = true;
        playing = false;
        position = 0;
    }
    void play() override
    {
        ++playCalls;
        playing = true;
        emitState(media_playback::MediaPlaybackState::Playing);
    }
    void pause() override
    {
        ++pauseCalls;
        playing = false;
        // 后端的**暂停**在模型里是 `Ready`（"装好了、可以放"）——与真后端那一层同一个映射
        // （`QMediaPlayer::PausedState` → `Ready`）。
        emitState(media_playback::MediaPlaybackState::Ready);
    }
    void stop() override
    {
        ++stopCalls;
        playing = false;
        position = 0;
        sourceLoaded = false; // 真后端在这里 `setSource({})`
        emitState(media_playback::MediaPlaybackState::Stopped);
    }
    void seek(qint64 positionMs) override
    {
        seeks << positionMs;
        position = positionMs;
        emitPosition(loadedId, positionMs);
    }
    bool isPlaying() const override { return playing; }

    void setVideoHost(QVideoWidget *host) override
    {
        videoHosts << host;
        lastHost = host;
    }
    void setVolume(double value) override { volumeValue = value; }
    double volume() const override { return volumeValue; }

    /// 测试推事件用的那几个入口（真后端由解码器触发它们）。
    void emitReady(qint64 durationMs)
    {
        duration = durationMs;
        if (onDuration) {
            onDuration(loadedId, durationMs);
        }
    }
    void emitPosition(const QString &id, qint64 positionMs)
    {
        position = positionMs;
        if (onPosition) {
            onPosition(id, positionMs);
        }
    }
    void emitState(media_playback::MediaPlaybackState state)
    {
        playing = state == media_playback::MediaPlaybackState::Playing;
        if (onState) {
            onState(loadedId, state);
        }
    }
    void emitError(const QString &id, const QString &message)
    {
        if (onError) {
            onError(id, message);
        }
    }

    QString loadedId;
    QStringList loaded;
    QStringList paths;
    QList<media_playback::MediaKind> kinds;
    QList<qint64> seeks;
    QList<QVideoWidget *> videoHosts;
    QVideoWidget *lastHost = nullptr;
    qint64 position = 0;
    qint64 duration = -1;
    double volumeValue = 0.8;
    int playCalls = 0;
    int pauseCalls = 0;
    int stopCalls = 0;
    bool playing = false;
    bool sourceLoaded = false;
};

} // namespace

class VoicePlaybackTest : public QObject
{
    Q_OBJECT

private slots:
    /// 进度滑块的取值：只有当前在响的那一条有自己的位置，其余一律 0。
    ///
    /// 这一条错了是**静默**的：另一行会显示成"放到中间"（它的时长就是别人的位置），
    /// 而用户看到的是"明明没点它，它却像在放"。
    void progressOnlyBelongsToTheMediaThatIsPlaying()
    {
        using media_playback::progressValueFor;
        QCOMPARE(progressValueFor(QStringLiteral("a"), QStringLiteral("a"), 4200, 60000),
                 qint64(4200));
        QCOMPARE(progressValueFor(QStringLiteral("a"), QStringLiteral("b"), 4200, 60000), qint64(0));
        QCOMPARE(progressValueFor(QStringLiteral("a"), QString(), 4200, 60000), qint64(0));
    }

    /// 位置被夹在 `[0, 时长]` 里，时长还没量出来时夹到上限（滑块的最大值就是它）。
    void progressIsClampedIntoTheSliderRange()
    {
        using media_playback::progressValueFor;
        QCOMPARE(progressValueFor(QStringLiteral("a"), QStringLiteral("a"), -50, 60000), qint64(0));
        QCOMPARE(progressValueFor(QStringLiteral("a"), QStringLiteral("a"), 90000, 60000),
                 qint64(60000));
        QCOMPARE(progressValueFor(QStringLiteral("a"), QStringLiteral("a"), 4200, 0), qint64(0));
    }

    /// 时长文案：超过一分钟的也要对（票 10 的第三条验收），而且与录像角标/播放窗**同一份口径**。
    void durationTextHandlesMoreThanAMinute()
    {
        QCOMPARE(media_playback::durationText(0), QStringLiteral("0:00"));
        QCOMPARE(media_playback::durationText(9000), QStringLiteral("0:09"));
        QCOMPARE(media_playback::durationText(65000), QStringLiteral("1:05"));
        QCOMPARE(media_playback::durationText(3723000), QStringLiteral("1:02:03"));
        QCOMPARE(media_playback::durationText(-1), QStringLiteral("--:--"));
        QCOMPARE(media_playback::durationText(65000), formatMediaTime(65000));
    }

    /// "当前位置 / 总长"：当前在响的那一条读模型里的进程，其余读 `0:00`——**而且每一行都
    /// 知道自己那一段有多长**。
    void positionTextFollowsTheActiveMedia()
    {
        media_playback::MediaPlaybackModel model;
        model.currentId = QStringLiteral("a");
        model.position = 3000;
        model.duration = 65000;
        model.state = media_playback::MediaPlaybackState::Playing;

        const auto textFor = [&model](const QString &id, qint64 fileDurationMs) {
            const media_playback::MediaPlaybackPresentation state =
                media_playback::presentationFor(id, model, fileDurationMs);
            const qint64 position = media_playback::progressValueFor(
                id, model.currentId, model.position, state.progressMax);
            return media_playback::positionText(position, state.durationMs);
        };
        QCOMPARE(textFor(QStringLiteral("a"), -1), QStringLiteral("0:03 / 1:05"));
        QCOMPARE(textFor(QStringLiteral("b"), 12000), QStringLiteral("0:00 / 0:12"));
        QCOMPARE(textFor(QStringLiteral("b"), -1), QStringLiteral("0:00 / --:--"));
        media_playback::MediaPlaybackModel loading = model;
        loading.state = media_playback::MediaPlaybackState::Loading;
        loading.duration = -1;
        const media_playback::MediaPlaybackPresentation loaded =
            media_playback::presentationFor(QStringLiteral("a"), loading, 70000);
        QCOMPARE(loaded.durationMs, qint64(70000));
        QCOMPARE(loaded.progressMax, qint64(70000));
    }

    /// 按钮上的字与 tooltip 由"这一条是不是当前在响的那一条、它是不是在放"决定。
    void buttonTextIsPlayUnlessThisMediaIsTheOnePlaying()
    {
        using media_playback::MediaPlaybackState;
        using media_playback::buttonTextFor;
        using media_playback::isPlayingMedia;
        QCOMPARE(buttonTextFor(QStringLiteral("a"), QStringLiteral("b"),
                               MediaPlaybackState::Playing),
                 QStringLiteral("播放"));
        QCOMPARE(buttonTextFor(QStringLiteral("a"), QStringLiteral("a"),
                               MediaPlaybackState::Playing),
                 QStringLiteral("暂停"));
        QCOMPARE(buttonTextFor(QStringLiteral("a"), QStringLiteral("a"),
                               MediaPlaybackState::Ready),
                 QStringLiteral("播放"));
        QVERIFY(isPlayingMedia(QStringLiteral("a"), QStringLiteral("a"),
                               MediaPlaybackState::Playing));
        QVERIFY(!isPlayingMedia(QStringLiteral("a"), QStringLiteral("a"),
                                MediaPlaybackState::Ready));
        QVERIFY(!isPlayingMedia(QString(), QString(), MediaPlaybackState::Playing));
    }

    /// 语音行"这一拍要不要重画"的判据：只有真正会改变画面的字段才算变了。
    ///
    /// 位置回调每秒约十次，但**非当前行**的呈现态在整段播放里是常量——`samePresentation`
    /// 对它们必须为真，否则每一行都会跟着每一次回调重做图标、样式表与整行重绘。
    void presentationEqualityOnlySeesVisibleChanges()
    {
        using media_playback::MediaPlaybackState;
        using media_playback::presentationFor;
        using media_playback::samePresentation;

        media_playback::MediaPlaybackModel model;
        model.currentId = QStringLiteral("a");
        model.position = 1000;
        model.duration = 5000;
        model.state = MediaPlaybackState::Playing;

        const media_playback::MediaPlaybackPresentation first =
            presentationFor(QStringLiteral("a"), model, 5000);
        QVERIFY(samePresentation(first, first));

        auto changed = first;
        changed.progressValue = 1001;
        QVERIFY(!samePresentation(first, changed));

        changed = first;
        changed.playing = false;
        QVERIFY(!samePresentation(first, changed));

        changed = first;
        changed.durationMs = -1;
        QVERIFY(!samePresentation(first, changed));

        // 非当前行：位置从 1000 走到 4000，它的呈现态一个字都不变。
        const media_playback::MediaPlaybackPresentation other =
            presentationFor(QStringLiteral("b"), model, 5000);
        model.position = 4000;
        QVERIFY(samePresentation(other, presentationFor(QStringLiteral("b"), model, 5000)));
    }

    /// **同一时刻只有一条在响**：点另一条时前一条被停掉（同一个后端、同一个 id 空间）。
    void playingAnotherMediaStopsThePreviousOne()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/数据/recordings/a.m4a"));
        QCOMPARE(fake->loadedId, QStringLiteral("a"));
        QCOMPARE(playback.currentId(), QStringLiteral("a"));
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);
        QCOMPARE(fake->playCalls, 1);

        fake->emitReady(65000);
        QCOMPARE(playback.duration(), qint64(65000));

        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/数据/recordings/b.m4a"));
        // 前一条被叫停；**清 source** 由假后端记下来（真后端里是 `setSource({})`）。
        QVERIFY(fake->stopCalls >= 1);
        QVERIFY(fake->sourceLoaded); // 新那一条已经装上
        QCOMPARE(fake->loadedId, QStringLiteral("b"));
        QCOMPARE(playback.currentId(), QStringLiteral("b"));
        QCOMPARE(playback.duration(), qint64(-1));
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
        QVERIFY(playback.isPlaying(QStringLiteral("b")));
    }

    /// 再点同一条 = 暂停；第三次点 = 接着放（**不重新从头开始、也不重新 load**）。
    void togglingTheSameMediaPausesAndResumesInPlace()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(9000);
        fake->emitPosition(QStringLiteral("a"), 3000);
        QCOMPARE(playback.position(), qint64(3000));
        const int stopsAfterLoad = fake->stopCalls;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a")); // 暂停
        QCOMPARE(fake->pauseCalls, 1);
        QCOMPARE(fake->loaded.size(), 1);
        QCOMPARE(fake->stopCalls, stopsAfterLoad); // 暂停**不清 source**
        QVERIFY(fake->sourceLoaded);
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
        QCOMPARE(playback.position(), qint64(3000));

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a")); // 接着放
        QCOMPARE(fake->playCalls, 2);
        QCOMPARE(fake->loaded.size(), 1);
        QCOMPARE(fake->stopCalls, stopsAfterLoad);
        QVERIFY(playback.isPlaying(QStringLiteral("a")));
        QCOMPARE(playback.position(), qint64(3000));
    }

    /// 切到另一条再切回来：从上次停下的位置接着放，不从头开始（语音/视频同一个 id 空间）。
    void switchingBackResumesWhereThePreviousMediaWasLeft()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(90000);
        fake->emitPosition(QStringLiteral("a"), 42000);

        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        QCOMPARE(playback.position(), qint64(0));
        QCOMPARE(playback.currentId(), QStringLiteral("b"));

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QCOMPARE(playback.currentId(), QStringLiteral("a"));
        QCOMPARE(playback.position(), qint64(42000));
        QCOMPARE(fake->seeks, QList<qint64>{42000});

        // 暂停着切走也算"停在 42 秒"：再回来仍是 42 秒。
        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a")); // 暂停
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QCOMPARE(playback.position(), qint64(42000));
    }

    /// 显式停止（关窗 / Esc / 关闭播放）**不留续播点**：再点这一条从头开始。
    void stoppingDiscardsTheResumePosition()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(90000);
        fake->emitPosition(QStringLiteral("a"), 30000);
        playback.stop();
        fake->seeks.clear();

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QCOMPARE(playback.position(), qint64(0));
        QVERIFY(fake->seeks.isEmpty());
    }

    /// 拖动进度 = 定位到那个位置：在放的那一条定位之后**还在放**，而且**不清 source**。
    void seekKeepsPlayingAndKeepsTheSource()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(90000);
        fake->emitPosition(QStringLiteral("a"), 1000);
        const int stopsAfterLoad = fake->stopCalls;

        playback.seek(QStringLiteral("a"), 42000);
        QCOMPARE(fake->seeks, QList<qint64>{42000});
        QCOMPARE(playback.position(), qint64(42000));
        QCOMPARE(fake->playCalls, 2);
        QVERIFY(playback.isPlaying(QStringLiteral("a")));
        QCOMPARE(fake->stopCalls, stopsAfterLoad);
        QVERIFY(fake->sourceLoaded);

        // 暂停时定位**不该**把它放起来
        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
        playback.seek(QStringLiteral("a"), 5000);
        QCOMPARE(fake->playCalls, 2);
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
        QCOMPARE(playback.position(), qint64(5000));
        QVERIFY(fake->sourceLoaded);
    }

    /// 定位**没在响的那一条**什么都别做。
    void seekToANonPlayingMediaIsIgnored()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(9000);
        playback.seek(QStringLiteral("b"), 4000);
        QVERIFY(fake->seeks.isEmpty());
        QCOMPARE(playback.currentId(), QStringLiteral("a"));
    }

    /// 后端报来**别的文件**的事件一律忽略：换文件时旧那一条的收尾事件会晚到。
    void eventsFromAnotherFileAreIgnored()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(9000);
        fake->emitPosition(QStringLiteral("a"), 2000);

        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        fake->emitPosition(QStringLiteral("a"), 8000); // 旧那一条的收尾事件
        QCOMPARE(playback.position(), qint64(0));
        QCOMPARE(playback.currentId(), QStringLiteral("b"));

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        // 切回来从上次停下的地方接着放（同一次运行内的续播点），而不是从头。
        QCOMPARE(playback.position(), qint64(2000));
        QCOMPARE(playback.duration(), qint64(-1));
    }

    /// 视图来去不影响模型（状态住在应用级模型里，行控件只是订阅者）。
    void theModelSurvivesViewsBeingReplaced()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(65000);
        fake->emitPosition(QStringLiteral("a"), 30000);
        fake->emitState(media_playback::MediaPlaybackState::Playing);

        QCOMPARE(playback.currentId(), QStringLiteral("a"));
        QVERIFY(playback.isPlaying(QStringLiteral("a")));
        QCOMPARE(playback.position(), qint64(30000));
        QCOMPARE(media_playback::progressValueFor(QStringLiteral("a"), playback.currentId(),
                                                  playback.position(), playback.duration()),
                 qint64(30000));
        QVERIFY(fake->playing);
    }

    /// 每一次变化都发一次 `changed()`。
    void everyChangeIsAnnounced()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;
        QSignalSpy spy(&playback, &media_playback::MediaPlayback::changed);

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QVERIFY(spy.count() >= 1);
        const int afterToggle = spy.count();
        fake->emitReady(9000);
        QCOMPARE(spy.count(), afterToggle + 1);
        fake->emitPosition(QStringLiteral("a"), 1000);
        QCOMPARE(spy.count(), afterToggle + 2);
        playback.seek(QStringLiteral("a"), 4000);
        QVERIFY(spy.count() > afterToggle + 2);
    }

    /// 打不开的文件有话说，而且换一条就清掉。
    void playbackFailureIsReportedAndCleared()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/missing.m4a"));
        fake->emitError(QStringLiteral("a"), QStringLiteral("no such file"));
        QVERIFY(playback.error().contains(QStringLiteral("no such file")));
        QVERIFY(playback.error().contains(QStringLiteral("播放失败")));
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));

        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        QVERIFY(playback.error().isEmpty());
    }

    /// **owner 语义**（决定票 07 第 4 条）：记下起播的那扇窗；关 owner 才停，关别的窗不影响。
    void ownerWindowStopsPlaybackOnlyWhenItCloses()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner ownerA;
        media_playback::MediaPlaybackOwner ownerB;

        playback.toggle(&ownerA, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QVERIFY(playback.owner() == &ownerA);

        // 关一扇**不是起播**的窗：播放不受影响
        playback.stopIfOwner(&ownerB);
        QCOMPARE(playback.currentId(), QStringLiteral("a"));
        QVERIFY(playback.isPlaying(QStringLiteral("a")));
        QVERIFY(fake->sourceLoaded);

        // 关起播窗：停播 + 清 source + 回 NoMedia
        playback.stopIfOwner(&ownerA);
        QCOMPARE(playback.currentId(), QString());
        QVERIFY(playback.owner() == nullptr);
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::NoMedia);
        QVERIFY(!fake->sourceLoaded);
    }

    /// 切到别处开始播时 owner 跟着换——原窗口随后关闭不该把新窗口的播放停掉。
    void switchingOwnerDoesNotLetTheOldWindowStopTheNewPlayback()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner ownerA;
        media_playback::MediaPlaybackOwner ownerB;

        playback.toggle(&ownerA, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        playback.toggle(&ownerB, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        QVERIFY(playback.owner() == &ownerB);

        playback.stopIfOwner(&ownerA);
        QCOMPARE(playback.currentId(), QStringLiteral("b"));
        QVERIFY(playback.isPlaying(QStringLiteral("b")));
    }

    /// **只有 owner 窗**的 reload 有权按"源还在不在"停播：应用级模型只有一份，时间线的
    /// reload 不该把独立视频窗里的视频停掉。
    void dropIfNotInIsScopedToTheOwnerWindow()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner ownerA;
        media_playback::MediaPlaybackOwner ownerB;

        playback.toggle(&ownerA, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        playback.dropIfNotIn(&ownerB, [](const QString &) { return false; });
        QCOMPARE(playback.currentId(), QStringLiteral("a"));
        QVERIFY(playback.isPlaying(QStringLiteral("a")));

        playback.dropIfNotIn(&ownerA, [](const QString &) { return false; });
        QCOMPARE(playback.currentId(), QString());
        QVERIFY(!fake->sourceLoaded);
    }

    /// 同一文件出现在两扇窗（时间线 + 独立视频窗 / 两块板）时，两边读的是**同一份**模型：
    /// 状态一致，在哪边暂停都生效；关非 owner 窗不停，关 owner 窗才停（决定票 07 第 1、4 条）。
    void twoWindowsShowingTheSameMediaStayInSync()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner windowA;
        media_playback::MediaPlaybackOwner windowB;
        const QString id = QStringLiteral("D:/videos/same.mp4");

        playback.play(&windowA, id, id, media_playback::MediaKind::Video);
        fake->emitReady(60000);
        fake->emitPosition(id, 4000);
        // 第二扇窗请求同一个文件：不重新 load，只把 owner/画面宿主接过来。
        playback.play(&windowB, id, id, media_playback::MediaKind::Video);
        QCOMPARE(fake->loaded.size(), 1);
        QVERIFY(playback.owner() == &windowB);

        const auto playingOnBothWindows = [&playback, &id]() {
            const media_playback::MediaPlaybackModel model = playback.snapshot();
            return media_playback::presentationFor(id, model).playing
                && media_playback::presentationFor(id, model).progressValue == model.position;
        };
        QVERIFY(playingOnBothWindows());

        // 从非 owner 的那扇按暂停：暂停的是同一条，两边一起变成"可续播"。
        playback.toggle(&windowA, id, id, media_playback::MediaKind::Video);
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::Ready);
        QCOMPARE(fake->pauseCalls, 1);
        QVERIFY(!playingOnBothWindows());
        QCOMPARE(fake->loaded.size(), 1); // 暂停**不清 source**、不重新 load
        QVERIFY(fake->sourceLoaded);

        // 从 owner 那扇续播：还是同一条、同一个位置。
        playback.toggle(&windowB, id, id, media_playback::MediaKind::Video);
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);
        QVERIFY(playingOnBothWindows());
        QCOMPARE(playback.position(), qint64(4000));

        // 关非 owner 窗：播放不受影响。
        playback.stopIfOwner(&windowA);
        QCOMPARE(playback.currentId(), id);
        QVERIFY(playback.isPlaying(id));

        // 关 owner 窗：停播 + 清 source + owner 清空。
        playback.stopIfOwner(&windowB);
        QCOMPARE(playback.currentId(), QString());
        QVERIFY(playback.owner() == nullptr);
        QVERIFY(!fake->sourceLoaded);
        QVERIFY(!playingOnBothWindows());
    }

    /// **撤销把源拿回来不自动恢复播放**（票 06 / 决定票 07 第 4 条）：源被删时停下，
    /// 之后同一来源重新出现只说明"仍然引用"，模型停在 `NoMedia`，用户要听再点。
    void undoBringingTheSourceBackDoesNotResumePlayback()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;
        const QString id = QStringLiteral("D:/videos/a.mp4");

        playback.toggle(&owner, id, id, media_playback::MediaKind::Video);
        QVERIFY(playback.isPlaying(id));
        const int loadsBefore = fake->loaded.size();

        // 删掉当前源：predicate 说不在了 → 停播 + 清 source
        playback.dropIfNotIn(&owner, [](const QString &) { return false; });
        QCOMPARE(playback.currentId(), QString());
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::NoMedia);
        QVERIFY(!fake->sourceLoaded);

        // 撤销把源拿回来：即便 predicate 又说"还在"，也**不会**重新 load 或起播。
        playback.dropIfNotIn(&owner, [&id](const QString &current) { return current == id; });
        QCOMPARE(playback.currentId(), QString());
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::NoMedia);
        QVERIFY(!fake->sourceLoaded);
        QCOMPARE(fake->loaded.size(), loadsBefore);
        QCOMPARE(fake->playCalls, 1);
    }

    /// 停掉：状态回到 `NoMedia`、**source 清掉**，而且后端真的被叫停了。
    void stopClearsTheSourceAndReturnsToNoMedia()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        fake->emitReady(9000);
        const int stopsBefore = fake->stopCalls;

        playback.stop();
        QCOMPARE(fake->stopCalls, stopsBefore + 1);
        QVERIFY(!fake->sourceLoaded);
        QCOMPARE(playback.currentId(), QString());
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::NoMedia);
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
        QCOMPARE(playback.duration(), qint64(-1));
        QCOMPARE(playback.position(), qint64(0));
    }

    /// 视频与音频**共用一个 id 空间**，只是视频多一个 `kind` 与画面宿主出口。
    void videoReportsItsKindAndGetsThePictureHost()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;
        // 模型只把指针转给后端，不会解引用它；这里用一个不透明的哨兵值即可。
        auto *host = reinterpret_cast<QVideoWidget *>(quintptr(0x1));

        playback.attachVideoHost(host);
        playback.toggle(&owner, QStringLiteral("D:/v.mp4"), QStringLiteral("D:/v.mp4"),
                        media_playback::MediaKind::Video);
        QCOMPARE(playback.kind(), media_playback::MediaKind::Video);
        QCOMPARE(playback.snapshot().kind, media_playback::MediaKind::Video);
        QCOMPARE(fake->kinds, QList<media_playback::MediaKind>{media_playback::MediaKind::Video});
        QCOMPARE(fake->lastHost, host);

        playback.detachVideoHost(host);
        QCOMPARE(fake->lastHost, nullptr);
    }

    /// **视频播放占用唯一解码名额**：装上视频源就占着（Playing 与 Paused 都算），
    /// 停播 / 换回音频才还回去。
    void videoPlaybackTakesTheOnlyDecodeSlot()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        auto gate = std::make_shared<media_playback::MediaDecodeGate>();
        playback.setDecodeGate(gate);
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("D:/v.mp4"), QStringLiteral("D:/v.mp4"),
                        media_playback::MediaKind::Video);
        QVERIFY(gate->playbackActive());

        // 暂停也算占着：媒体还装着，解码器还没归还
        playback.toggle(&owner, QStringLiteral("D:/v.mp4"), QStringLiteral("D:/v.mp4"),
                        media_playback::MediaKind::Video);
        QVERIFY(gate->playbackActive());

        playback.stop();
        QVERIFY(!gate->playbackActive());

        // 换回语音：语音没有视频解码器，不占名额
        playback.toggle(&owner, QStringLiteral("D:/a.m4a"), QStringLiteral("D:/a.m4a"),
                        media_playback::MediaKind::Audio);
        QVERIFY(!gate->playbackActive());
    }

    /// 从视频切到语音也把解码名额还回去（同一个后端换 source，判断不能漏）。
    void switchingVideoToAudioReleasesTheDecodeSlot()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        auto gate = std::make_shared<media_playback::MediaDecodeGate>();
        playback.setDecodeGate(gate);
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("D:/v.mp4"), QStringLiteral("D:/v.mp4"),
                        media_playback::MediaKind::Video);
        QVERIFY(gate->playbackActive());
        playback.toggle(&owner, QStringLiteral("D:/a.m4a"), QStringLiteral("D:/a.m4a"),
                        media_playback::MediaKind::Audio);
        QVERIFY(!gate->playbackActive());
        QCOMPARE(fake->kinds, (QList<media_playback::MediaKind>{media_playback::MediaKind::Video,
                                                               media_playback::MediaKind::Audio}));
    }

    /// **构造窗口时不建后端**：工厂只在第一次真的要放某一条时才被调用（ADR-0082）。
    void theBackendIsBuiltOnFirstUseNotAtConstruction()
    {
        int created = 0;
        media_playback::MediaPlayback playback;
        playback.setBackendFactory([&created]() {
            ++created;
            return std::unique_ptr<media_playback::MediaBackend>(new FakeBackend);
        });
        media_playback::MediaPlaybackOwner owner;
        QCOMPARE(created, 0);

        playback.stop();
        playback.seek(QStringLiteral("a"), 1000);
        playback.dropIfNotIn(&owner, [](const QString &) { return false; });
        QCOMPARE(created, 0);

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QCOMPARE(created, 1);
        QVERIFY(playback.isPlaying(QStringLiteral("a")));

        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        playback.stop();
        playback.toggle(&owner, QStringLiteral("b"), QStringLiteral("D:/b.m4a"));
        QCOMPARE(created, 1);
    }

    /// 工厂交不出东西（后端建不起来）时模型保持空闲，不崩、也不假装在放。
    void aFactoryThatYieldsNothingLeavesTheModelIdle()
    {
        media_playback::MediaPlayback playback;
        playback.setBackendFactory(
            []() { return std::unique_ptr<media_playback::MediaBackend>(); });
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("D:/a.m4a"));
        QCOMPARE(playback.currentId(), QString());
        QCOMPARE(playback.state(), media_playback::MediaPlaybackState::NoMedia);
        QVERIFY(!playback.isPlaying(QStringLiteral("a")));
    }

    /// 时长优先用调用方量好的那一份（语音行已经从容器头备忘拿到），不再自己 probe。
    void durationHintAvoidsASecondContainerRead()
    {
        auto *fake = new FakeBackend;
        media_playback::MediaPlayback playback;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));
        media_playback::MediaPlaybackOwner owner;

        playback.toggle(&owner, QStringLiteral("a"), QStringLiteral("this-file-does-not-exist.m4a"),
                        media_playback::MediaKind::Audio, 42000);
        QCOMPARE(playback.duration(), qint64(42000));
    }
};

QTEST_MAIN(VoicePlaybackTest)
#include "VoicePlaybackTest.moc"
