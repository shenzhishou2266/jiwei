// 媒体事实备忘（`windows/MediaFactsMemo.h`，架构审查候选 4）的测试。
//
// 这一层守的是**两件静默的事**：
//
//   1. **答的数没变**。备忘只是"别读第二遍"，量出来的时长必须与直接 `probeFacts` 一模一样
//      ——差一秒只会让那一行写着另一个数字，没有任何东西会报错。所以下面对**真的写出来的文件**
//      断言时长，不是断言"缓存里有东西"。
//   2. **备忘真的在备忘，而且次数/字节数说得准**。它的全部价值是"同一段音频在一次会话里
//      只读一次容器头"（建行那一次与点播放那一次命中同一份）；判据不能是内部计数，而是可观察的：
//      **把文件删掉，再问一次仍然量得出**（读过的那一份在手）。`reads()` / `readsOf()` /
//      `bytesRead()` 就是探针（`--debug-voice-player`）拿去断言"读了几次、多少字节"的那几个数
//      ——它们必须**真的**只数真读盘，命中备忘不算。
//
// 容器头那一步不吃 QtMultimedia（`MediaFacts` 只碰 `QFile`），所以本测试直接写真文件、直接问
// 这一层，不需要注入假设备（与 `MediaFactsTest.cpp` 同一条）。
#include "windows/MediaFactsMemo.h"

#include <QDir>
#include <QFile>
#include <QtTest>

using namespace jiwei;

namespace
{

/// 每个用例一个隔离目录（本仓约定：测试一律用隔离的数据目录，不碰真实数据）。
QString makeTempDir(const QString &tag)
{
    const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-mediafacts-memo-") + tag;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    return dir;
}

/// 一份最小 MP4：`ftyp` + `moov/mvhd`（只放时长，`MediaFactsMemoTest` 不关心几何）。
QByteArray minimalMp4(quint32 timescale, quint32 duration)
{
    const auto be32 = [](quint32 value) {
        return QByteArray(1, char((value >> 24) & 0xFF)) + QByteArray(1, char((value >> 16) & 0xFF))
               + QByteArray(1, char((value >> 8) & 0xFF)) + QByteArray(1, char(value & 0xFF));
    };
    const auto box = [](const char *type, const QByteArray &payload) {
        const quint32 size = quint32(8 + payload.size());
        return QByteArray(1, char((size >> 24) & 0xFF)) + QByteArray(1, char((size >> 16) & 0xFF))
               + QByteArray(1, char((size >> 8) & 0xFF)) + QByteArray(1, char(size & 0xFF))
               + QByteArray(type) + payload;
    };
    const QByteArray mvhd = QByteArray(1, 0) + QByteArray(3, 0) + be32(0) + be32(0) + be32(timescale)
                            + be32(duration) + QByteArray(80, 0);
    return box("ftyp", QByteArrayLiteral("isom") + QByteArray(4, 0)) + box("moov", box("mvhd", mvhd));
}

/// 写一份文件（内容为字节），返回路径。写不进去返回空。
QString writeFile(const QString &dir, const QString &name, const QByteArray &bytes)
{
    const QString path = dir + QLatin1Char('/') + name;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return QString();
    }
    file.write(bytes);
    file.close();
    return path;
}

} // namespace

class MediaFactsMemoTest : public QObject
{
    Q_OBJECT

private slots:
    /// 同一个文件问两遍：**只读一次**，两遍答同一个时长（备忘命中的那一次不摸盘）。
    void readsOnceAndAnswersTheSameFact()
    {
        const QString dir = makeTempDir(QStringLiteral("once"));
        const QString path = writeFile(dir, QStringLiteral("a.m4a"), minimalMp4(48000, 3360000));
        QVERIFY(!path.isEmpty());

        media_facts::MediaFactsMemo memo;
        QCOMPARE(memo.durationMs(path), qint64(70000));
        QCOMPARE(memo.durationMs(path), qint64(70000)); // 第二遍：命中备忘
        QCOMPARE(memo.reads(), 1);                      // 真读盘只有一次
        QCOMPARE(memo.readsOf(path), 1);
        QVERIFY(memo.bytesReadOf(path) > 0);            // 确实读到了字节（不是"没读也算命中"）
        QCOMPARE(memo.get(path).durationMs, qint64(70000)); // 整份事实也一致

        QDir(dir).removeRecursively();
    }

    /// **备忘真的在备忘**：文件删掉之后再问，仍然量得出（读过的那一份在手），读次数不涨。
    /// 这一条同时钉住"文件换了内容不重读"这条明确接受的代价。
    void answersAgainAfterTheFileIsGone()
    {
        const QString dir = makeTempDir(QStringLiteral("gone"));
        const QString path = writeFile(dir, QStringLiteral("kept.m4a"), minimalMp4(48000, 960000));
        QVERIFY(!path.isEmpty());

        media_facts::MediaFactsMemo memo;
        QCOMPARE(memo.durationMs(path), qint64(20000));
        QCOMPARE(memo.reads(), 1);

        QVERIFY(QFile::remove(path));
        QCOMPARE(memo.durationMs(path), qint64(20000)); // 文件没了也还答得出
        QCOMPARE(memo.reads(), 1);                      // 没有再去读一次

        QDir(dir).removeRecursively();
    }

    /// 读不出来的（文件不在）也**记下来**：同一段音频不会每建一次行都去摸一次盘。
    /// （与 `ImageThumbnailMemo` 的 `m_sources` 存失效尺寸同一条。）
    void missingFilesAreRemembered()
    {
        const QString dir = makeTempDir(QStringLiteral("missing"));
        const QString missing = dir + QStringLiteral("/not-there.m4a");

        media_facts::MediaFactsMemo memo;
        QCOMPARE(memo.durationMs(missing), qint64(-1));
        QCOMPARE(memo.durationMs(missing), qint64(-1));
        QCOMPARE(memo.readsOf(missing), 1); // 只摸了一次盘
        QCOMPARE(memo.reads(), 1);

        QDir(dir).removeRecursively();
    }

    /// 次数与字节数**按文件分别记**：两段音频各读一次；总数 = 两份之和。
    void countsAndBytesArePerFile()
    {
        const QString dir = makeTempDir(QStringLiteral("perfile"));
        const QString a = writeFile(dir, QStringLiteral("a.m4a"), minimalMp4(48000, 960000));
        const QString b = writeFile(dir, QStringLiteral("b.m4a"), minimalMp4(48000, 1440000));
        QVERIFY(!a.isEmpty() && !b.isEmpty());

        media_facts::MediaFactsMemo memo;
        QCOMPARE(memo.durationMs(a), qint64(20000));
        QCOMPARE(memo.durationMs(b), qint64(30000));
        QCOMPARE(memo.reads(), 2);
        QCOMPARE(memo.readsOf(a), 1);
        QCOMPARE(memo.readsOf(b), 1);
        QCOMPARE(memo.readsOf(dir + QStringLiteral("/never-asked.m4a")), 0); // 没问过的 = 0 次
        QCOMPARE(memo.bytesRead(), memo.bytesReadOf(a) + memo.bytesReadOf(b));

        QDir(dir).removeRecursively();
    }

    /// 探针读的"备了几条"（`--debug-timeline-mem`）：按**路径**计，同一段问两遍仍是一条。
    void entryCountCountsDistinctPaths()
    {
        const QString dir = makeTempDir(QStringLiteral("entries"));
        const QString a = writeFile(dir, QStringLiteral("a.m4a"), minimalMp4(48000, 960000));
        const QString b = writeFile(dir, QStringLiteral("b.m4a"), minimalMp4(48000, 1440000));
        QVERIFY(!a.isEmpty() && !b.isEmpty());

        media_facts::MediaFactsMemo memo;
        QCOMPARE(memo.entryCount(), 0);
        QCOMPARE(memo.durationMs(a), qint64(20000));
        QCOMPARE(memo.entryCount(), 1);
        QCOMPARE(memo.durationMs(a), qint64(20000)); // 命中：不增
        QCOMPARE(memo.entryCount(), 1);
        QCOMPARE(memo.durationMs(b), qint64(30000));
        QCOMPARE(memo.entryCount(), 2);

        QDir(dir).removeRecursively();
    }

    /// **共享账本按字节生效、先淘汰最久没用的**（ADR-0087）：把上界压到两条半，
    /// "中间用过又放下的"那一条先走——再问它要重新读一次容器头。
    void budgetEvictsTheLeastRecentlyUsed()
    {
        const QString dir = makeTempDir(QStringLiteral("budget"));
        const QString a = writeFile(dir, QStringLiteral("a.m4a"), minimalMp4(48000, 960000));
        const QString b = writeFile(dir, QStringLiteral("b.m4a"), minimalMp4(48000, 1440000));
        const QString c = writeFile(dir, QStringLiteral("c.m4a"), minimalMp4(48000, 1920000));
        QVERIFY(!a.isEmpty() && !b.isEmpty() && !c.isEmpty());

        MediaBudget budget;
        media_facts::MediaFactsMemo memo(&budget);
        QCOMPARE(memo.durationMs(a), qint64(20000));
        const qsizetype oneFact = budget.usedBytes(); // 一条事实在总账上的字节数
        QVERIFY(oneFact > 0);
        budget.setMaxBytes(oneFact * 2 + oneFact / 2);

        QCOMPARE(memo.durationMs(b), qint64(30000));
        QCOMPARE(memo.durationMs(a), qint64(20000)); // A 刚用过 → B 变成最久没用
        QCOMPARE(memo.durationMs(c), qint64(40000));
        QVERIFY2(memo.usedBytes() <= budget.maxBytes(), "占用不得超过共享账本的上界");
        QCOMPARE(memo.reads(), 3);

        QCOMPARE(memo.durationMs(b), qint64(30000)); // B 被淘汰：再读一次容器头
        QCOMPARE(memo.reads(), 4);
        QVERIFY2(memo.usedBytes() <= budget.maxBytes(), "重读之后仍不得超过上界");

        QDir(dir).removeRecursively();
    }

    /// **探针专用的按路径计数只在探针进程里挂**（ADR-0087）：普通进程两条总数照旧精确，
    /// 但不为每个路径常驻一张表（`readsOf` / `bytesReadOf` 返回 0）。
    void perPathAccountingIsProbeOnly()
    {
        const QString dir = makeTempDir(QStringLiteral("probeonly"));
        const QString path = writeFile(dir, QStringLiteral("a.m4a"), minimalMp4(48000, 960000));
        QVERIFY(!path.isEmpty());

        media_facts::MediaFactsMemo quiet(nullptr, false);
        QCOMPARE(quiet.durationMs(path), qint64(20000));
        QCOMPARE(quiet.durationMs(path), qint64(20000));
        QCOMPARE(quiet.reads(), 1);
        QVERIFY(quiet.bytesRead() > 0);
        QCOMPARE(quiet.readsOf(path), 0);     // 普通进程：不挂
        QCOMPARE(quiet.bytesReadOf(path), 0);

        media_facts::MediaFactsMemo probe(nullptr, true);
        QCOMPARE(probe.durationMs(path), qint64(20000));
        QCOMPARE(probe.durationMs(path), qint64(20000));
        QCOMPARE(probe.reads(), 1);
        QCOMPARE(probe.readsOf(path), 1);     // 探针进程：照旧
        QVERIFY(probe.bytesReadOf(path) > 0);

        QDir(dir).removeRecursively();
    }

    /// 事实表也有**条数上界**（ADR-0087）：文件不存在也记（不重读），但表本身不再无界。
    void pathTableIsBounded()
    {
        media_facts::MediaFactsMemo memo(nullptr, false);
        const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-mediafacts-bounded");
        for (int i = 0; i < int(media_facts::MediaFactsMemo::kMaxPathEntries) + 64; ++i) {
            memo.durationMs(dir + QStringLiteral("/missing-%1.m4a").arg(i));
        }
        QCOMPARE(memo.entryCount(), media_facts::MediaFactsMemo::kMaxPathEntries);
    }

    /// 空路径**没有备忘可言**（也不会真读盘）：答"量不出来"，一次都不计数。
    void emptyPathIsNotMemoizedNorCounted()
    {
        media_facts::MediaFactsMemo memo;
        QCOMPARE(memo.durationMs(QString()), qint64(-1));
        QCOMPARE(memo.durationMs(QString()), qint64(-1));
        QCOMPARE(memo.reads(), 0);
        QCOMPARE(memo.readsOf(QString()), 0);
    }
};

QTEST_APPLESS_MAIN(MediaFactsMemoTest)
#include "MediaFactsMemoTest.moc"
