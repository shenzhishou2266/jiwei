// 板内视频的画面出口：搜索/筛选把正在播的卡藏起来，只是“收 placement”，不是停止播放。
// 卡回来时播放器仍应挂着同一块 QVideoWidget（或至少重新挂上），否则进度/声音都正常、
// 画面却是黑屏（2026-11 合入后手验抓到的回归）。
//
// 真画面 offscreen 覆盖不了，这里钉住可测的那条状态：宿主在 hide→show 之后仍附着、
// 隐藏期间不反复 setVideoOutput；停播/重开后与“别的路径摘掉出口再回到这张卡”也各一条。
#include "windows/BoardMediaRuntime.h"

#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QVideoWidget>

#include "data/TimelineAttachments.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardScene.h"
#include "windows/BoardView.h"
#include "windows/BoardVideoOverlay.h"
#include "windows/MediaPlayback.h"

namespace jiwei
{

namespace
{

class FakeBackend : public media_playback::MediaBackend
{
public:
    void load(const QString &id, const QString &, media_playback::MediaKind) override
    {
        loadedId = id;
        playing = false;
    }
    void play() override
    {
        playing = true;
        if (onState) {
            onState(loadedId, media_playback::MediaPlaybackState::Playing);
        }
    }
    void pause() override
    {
        playing = false;
        if (onState) {
            onState(loadedId, media_playback::MediaPlaybackState::Ready);
        }
    }
    void stop() override
    {
        playing = false;
        if (onState) {
            onState(loadedId, media_playback::MediaPlaybackState::Stopped);
        }
    }
    void seek(qint64) override {}
    bool isPlaying() const override { return playing; }
    void setVideoHost(QVideoWidget *host) override
    {
        lastHost = host;
        ++hostCalls;
    }

    QString loadedId;
    bool playing = false;
    QVideoWidget *lastHost = nullptr;
    int hostCalls = 0;
};

BoardCard videoCard(const QString &id, const QString &path)
{
    BoardCard card;
    card.id = id;
    card.kind = BoardCardKind::Attachment;
    card.sourceKind = AttachmentKind::kVideo;
    card.sourcePath = path;
    card.rect = QRectF(0, 0, 320, 180);
    card.fixedSize = true;
    return card;
}

} // namespace

class BoardVideoHostReattachTest : public QObject
{
    Q_OBJECT

private slots:
    void filterHideKeepsHostAttachedAndShowRestoresIt()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile clip(dir.filePath(QStringLiteral("clip.mp4")));
        QVERIFY(clip.open(QIODevice::WriteOnly));
        clip.write("not a real video; the fake backend never decodes it");
        clip.close();

        BoardDocument document;
        document.cards = {videoCard(QStringLiteral("video"), clip.fileName())};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);

        media_playback::MediaPlayback playback;
        auto *fake = new FakeBackend;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));

        BoardMediaRuntime runtime(view, scene, &playback, nullptr);
        runtime.documentChanged(document, dir.path());
        QVERIFY(runtime.toggleCard(QStringLiteral("video")));
        QTRY_COMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);

        BoardVideoOverlay *overlay = runtime.overlay();
        QVERIFY(overlay != nullptr);
        QVideoWidget *host = overlay->debugVideoHost();
        QVERIFY(host != nullptr);
        QVERIFY(overlay->debugHostAttached());
        QCOMPARE(playback.videoHost(), host);
        const int callsAfterStart = fake->hostCalls;
        QCOMPARE(runtime.activeCardId(), QStringLiteral("video"));

        // 搜索词把正在播的卡筛掉：只收画面，出口必须仍挂在播放器上。
        BoardCardItem *item = scene.cardItem(QStringLiteral("video"));
        QVERIFY(item != nullptr);
        item->setVisible(false);
        scene.refreshLinkVisibility();
        runtime.cardGeometryChanged();
        QVERIFY(!item->isVisible());
        QVERIFY(!overlay->pictureSuspended());
        QVERIFY(!overlay->hostVisible());
        QTest::qWait(20);
        QVERIFY2(!overlay->hostVisible(), "host came back while the card was still filtered out");
        QVERIFY(overlay->debugHostAttached());
        QCOMPARE(playback.videoHost(), host);
        QCOMPARE(fake->hostCalls, callsAfterStart); // 隐藏不该摘掉/重挂出口

        // 清空搜索：同一块宿主直接贴回，不需要重新 setVideoOutput。
        item->setVisible(true);
        scene.refreshLinkVisibility();
        runtime.cardGeometryChanged();
        QTest::qWait(20);
        QVERIFY(overlay->debugHostAttached());
        QVERIFY(overlay->hostVisible());
        QCOMPARE(playback.videoHost(), host);
        QCOMPARE(fake->hostCalls, callsAfterStart);

        runtime.stop();
    }

    void stopAndReplayReattachesTheHost()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile clip(dir.filePath(QStringLiteral("clip.mp4")));
        QVERIFY(clip.open(QIODevice::WriteOnly));
        clip.write("not a real video");
        clip.close();

        BoardDocument document;
        document.cards = {videoCard(QStringLiteral("video"), clip.fileName())};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);

        media_playback::MediaPlayback playback;
        auto *fake = new FakeBackend;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));

        BoardMediaRuntime runtime(view, scene, &playback, nullptr);
        runtime.documentChanged(document, dir.path());
        QVERIFY(runtime.toggleCard(QStringLiteral("video")));
        QTRY_COMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);

        BoardVideoOverlay *overlay = runtime.overlay();
        QVERIFY(overlay != nullptr);
        QVideoWidget *host = overlay->debugVideoHost();
        QVERIFY(host != nullptr);

        runtime.stop();
        QVERIFY(!overlay->debugHostAttached());
        QVERIFY(playback.videoHost() == nullptr);

        // 停播后从同一张卡重新起播：必须重新挂上出口。
        QVERIFY(runtime.toggleCard(QStringLiteral("video")));
        QTRY_COMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);
        QVERIFY(overlay->debugHostAttached());
        QCOMPARE(playback.videoHost(), host);

        runtime.stop();
    }

    void setCardGeometryReattachesAHostDetachedElsewhere()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile clip(dir.filePath(QStringLiteral("clip.mp4")));
        QVERIFY(clip.open(QIODevice::WriteOnly));
        clip.write("not a real video");
        clip.close();

        BoardDocument document;
        document.cards = {videoCard(QStringLiteral("video"), clip.fileName())};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);

        media_playback::MediaPlayback playback;
        auto *fake = new FakeBackend;
        playback.setBackend(std::unique_ptr<media_playback::MediaBackend>(fake));

        BoardMediaRuntime runtime(view, scene, &playback, nullptr);
        runtime.documentChanged(document, dir.path());
        QVERIFY(runtime.toggleCard(QStringLiteral("video")));
        QTRY_COMPARE(playback.state(), media_playback::MediaPlaybackState::Playing);

        BoardVideoOverlay *overlay = runtime.overlay();
        QVERIFY(overlay != nullptr);
        QVideoWidget *host = overlay->debugVideoHost();
        QVERIFY(host != nullptr);

        // 模拟“别的窗口接手 / 停播后重建”把出口摘掉，而播放模型仍在播这一条。
        playback.detachVideoHost(host);
        QVERIFY(!overlay->debugHostAttached());
        const int callsAfterDetach = fake->hostCalls;

        BoardCardItem *item = scene.cardItem(QStringLiteral("video"));
        QVERIFY(item != nullptr);
        overlay->setCardGeometry(
            QStringLiteral("video"),
            item->mapToScene(item->thumbnailBodyRect()).boundingRect(), true);
        QVERIFY(overlay->debugHostAttached());
        QCOMPARE(playback.videoHost(), host);
        QCOMPARE(fake->hostCalls, callsAfterDetach + 1); // 只补一次，不重复 setVideoOutput

        runtime.stop();
    }
};

} // namespace jiwei

QTEST_MAIN(jiwei::BoardVideoHostReattachTest)
#include "BoardVideoHostReattachTest.moc"
