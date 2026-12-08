// `windows/MediaCaches.h` 的测试：共享靠租约，最后一个窗口关掉时缓存真的释放。
//
// 这条寿命约定是 P1-6 的关键：如果应用级缓存活到进程退出，`--debug-timeline-mem` 的
// `afterClose`（关窗后 private 下降）就不再成立，用户也会在关掉时间线后继续背着最多
// 48 MB 图片 + 48 MB 视频。这里用弱引用语义直接钉住：
//   - 两个租约 → 同一个对象、同一个 id；
//   - 放掉一个 → 另一个仍有效；
//   - 最后一个放掉 → `alive()==false`；再 acquire 是**新的一份**（id 不同、缓存是空的）。
#include "windows/MediaCaches.h"

#include <QDir>
#include <QImage>

#include <QtTest>

using namespace jiwei;

class MediaCacheStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void sharesWhileAnyWindowIsOpen()
    {
        MediaCacheStore store;
        QVERIFY(!store.alive());

        auto first = store.acquire();
        QVERIFY(first != nullptr);
        QVERIFY(store.alive());
        const quint64 id = first->id;

        auto second = store.acquire();
        QCOMPARE(second.get(), first.get());
        QCOMPARE(second->id, id);
        QVERIFY(store.alive());
    }

    void releasesWhenTheLastWindowCloses()
    {
        MediaCacheStore store;
        auto first = store.acquire();
        auto second = store.acquire();
        const quint64 oldId = first->id;

        first.reset();
        QVERIFY(store.alive()); // 第二个窗口还在
        QCOMPARE(second->id, oldId);

        second.reset();
        QVERIFY(!store.alive()); // 最后一个窗口关掉：缓存析构

        auto reopened = store.acquire();
        QVERIFY(reopened != nullptr);
        QVERIFY(reopened->id != oldId); // 新会话/新窗口拿到的是新的一份，不继承上一轮的位图
    }

    /// 缓存对象本身仍是三份备忘的聚合：这里只确认构造出来时都是空的（不触发解码/读盘）。
    void startsEmpty()
    {
        MediaCacheStore store;
        auto caches = store.acquire();
        QCOMPARE(caches->images.entryCount(), 0);
        QCOMPARE(caches->images.sourceCount(), 0);
        QCOMPARE(caches->videos.entryCount(), 0);
        QCOMPARE(caches->facts.entryCount(), 0);
        QCOMPARE(caches->facts.reads(), 0);
        QCOMPARE(caches->usedBytes(), qsizetype(0));
        QCOMPARE(caches->maxBytes(), MediaCaches::kMaxBytes);
    }

    /// **三份备忘共用同一个上界**（ADR-0087）：图片、视频、容器头事实都记在同一本账上，
    /// 视频挤进来时最久没用的图片被淘汰；总账 = 三份之和且不超过上界。
    void oneLedgerAcrossImagesVideosAndFacts()
    {
        const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-mediacache-ledger");
        QDir(dir).removeRecursively();
        QDir().mkpath(dir);
        const QString imagePath = dir + QStringLiteral("/pic.png");
        QImage image(400, 300, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(imagePath, "PNG"));

        const auto fakeVideo = [](const QString &) {
            video_thumbs::VideoThumbnail out;
            out.durationMs = 1000;
            out.frame = QImage(1920, 1080, QImage::Format_RGB32);
            out.frame.fill(Qt::black);
            return out;
        };

        const qsizetype budgetBytes = 300 * 1024;
        MediaCaches caches(fakeVideo, budgetBytes);
        QVERIFY(!caches.images.get(imagePath, QSize(180, 120)).isNull());
        caches.facts.get(dir + QStringLiteral("/missing.m4a"));
        const qsizetype beforeVideo = caches.usedBytes();
        QVERIFY(beforeVideo > caches.images.usedBytes()); // 事实那一条也记在总账上

        caches.videos.get(QStringLiteral("clip.mp4")); // 视频那一张比剩下的额度大：挤出最久没用的
        QVERIFY2(caches.usedBytes() <= caches.maxBytes(), "三份备忘共用同一个上界");
        QCOMPARE(caches.usedBytes(),
                 caches.images.usedBytes() + caches.videos.usedBytes() + caches.facts.usedBytes());
        QVERIFY2(caches.images.entryCount() == 0, "最久没用的图片被视频挤出总账");
        QCOMPARE(caches.videos.entryCount(), 1);

        QDir(dir).removeRecursively();
    }
};

QTEST_MAIN(MediaCacheStoreTest)
#include "MediaCacheStoreTest.moc"
