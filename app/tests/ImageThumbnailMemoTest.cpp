// 图片缩略图来源（`windows/ImageThumbnailMemo.h`，架构审查候选 1）的测试。
//
// 这一层守的是**两件静默的事**：
//
//   1. **几何一点没变**。"尺寸从文件头算"与"从解出来的位图倒推"必须给出同一个数字——
//      差一个像素，卡片上那一排缩略图的基线就错开，而错开只看得出来"好像不太齐"，
//      没有任何东西会报错。所以这里拿 `QImage::scaled(box, KeepAspectRatio)` 当**口径的源头**
//      逐例对比（那一句正是卡片原来的算法）。
//
//      其中 `boxClampsBothSides` 那一条**立起来就是为了钉住一个真发生的错**：这一层曾经收的是
//      "上限边长"（180）而不是**框**（180x120），于是少了一次 120 的钳制——400x300 的图算成
//      180x135，项高从 128 变成 143。卡片照样画得出来，只是每一行都比原来高，是
//      `--card-attachments-probe` 的几何清单才逮到的。所以"框"这件事要有一条自己的断言。
//   2. **备忘真的在备忘**。它的全部价值是"同一个文件在一次会话里只解一遍"；判据不能是
//      内部计数，而是可观察的：**把文件删掉，再问一次仍然拿得到**（解过的那一份在手，
//      头里的尺寸也在手）。这一条同时钉住"文件换了内容不重解"这条明确接受的代价。
//
// 真解码器不进单测这条规矩在这里不适用：图片解码在 QtGui 里（不是 QtMultimedia），
// 所以本测试直接写真 PNG 文件、直接问这一层——不需要注入假设备。
#include "windows/ImageThumbnailMemo.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QSize>
#include <QVector>
#include <QtTest>

#include <functional>

using namespace jiwei;

namespace
{

/// 每个用例一个隔离目录（本仓约定：测试一律用隔离的数据目录，不碰真实数据）。
QString makeTempDir(const QString &tag)
{
    const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-imthumb-") + tag;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    return dir;
}

/// 写一张真 PNG（尺寸是给的，内容是纯色：这里只关心几何与"解没解出来"）。
QString writePng(const QString &dir, const QString &name, const QSize &size)
{
    const QString path = dir + QLatin1Char('/') + name;
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::red);
    if (!image.save(path, "PNG")) {
        return QString();
    }
    return path;
}

/// 等异步回调 / 线程把状态推到谓词为真（测试里不 sleep 死等）。
bool waitUntil(const std::function<bool()> &predicate, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeoutMs) {
        QTest::qWait(5);
    }
    return predicate();
}

} // namespace

class ImageThumbnailMemoTest : public QObject
{
    Q_OBJECT

private slots:
    /// 尺寸口径：与卡片原来的算法（`QImage::scaled(box, KeepAspectRatio)`）逐例相同。
    /// 含**只缩不放**（小图原样）与**除不尽**（1000x333）两条边界。
    void sizeMatchesTheBitmapAlgorithm()
    {
        const QString dir = makeTempDir(QStringLiteral("size"));
        struct Case
        {
            QSize source;
            QSize box;
        };
        const QVector<Case> cases = {
            {QSize(400, 300), QSize(180, 120)},  // 卡片那一档：横图按高钳
            {QSize(200, 400), QSize(180, 120)},  // 竖图：按高钳到 120
            {QSize(1000, 333), QSize(180, 120)}, // 除不尽：验四舍五入的口径一致
            {QSize(80, 40), QSize(180, 120)},    // 比框小：**不放大**
            {QSize(180, 120), QSize(180, 120)},  // 正好等于框
        };
        ImageThumbnailMemo memo;
        int index = 0;
        for (const Case &item : cases) {
            const QString path = writePng(dir, QStringLiteral("case%1.png").arg(index++), item.source);
            QVERIFY(!path.isEmpty());
            const QSize expected =
                QImage(item.source, QImage::Format_RGB32).scaled(item.box, Qt::KeepAspectRatio).size();
            QCOMPARE(memo.sizeOf(path, item.box), expected);
        }
        QDir(dir).removeRecursively();
    }

    /// **框要两边都钳**（见文件头：这一条是为一个真发生的错立的）：400x300 在 180x120 的框里
    /// 是 160x120，不是 180x135——后者是"只钳一边"（把 180 当上限边长）算出来的，会让每一项
    /// 高 15px、卡片整体高 45px，而画面上只表现成"这一条比印象里高一点"。
    void boxClampsBothSides()
    {
        const QString dir = makeTempDir(QStringLiteral("box"));
        const QString path = writePng(dir, QStringLiteral("wide.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        QCOMPARE(memo.sizeOf(path, QSize(180, 120)), QSize(160, 120));
        QCOMPARE(memo.get(path, QSize(180, 120)).size(), QSize(160, 120));
        // 同一个文件、同一个"上限边长"但**不是**同一个框 → 不是同一个答案（键因此按框记）
        QCOMPARE(memo.sizeOf(path, QSize(180, 180)), QSize(180, 135));
        QDir(dir).removeRecursively();
    }

    /// 解出来的位图就是**框内**那一个（不是原图），与尺寸那一半同源。
    void decodedBitmapHonoursTheBox()
    {
        const QString dir = makeTempDir(QStringLiteral("decode"));
        const QString path = writePng(dir, QStringLiteral("big.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        const QSize box(180, 120);
        const QSize expected = memo.sizeOf(path, box);
        const QImage image = memo.get(path, box);
        QVERIFY(!image.isNull());
        QCOMPARE(image.size(), expected);
        QDir(dir).removeRecursively();
    }

    /// **备忘真的在备忘**：文件删掉之后再问，仍然拿得到（解过的那一份 + 头里的尺寸都在手）。
    void answersAgainAfterTheFileIsGone()
    {
        const QString dir = makeTempDir(QStringLiteral("memo"));
        const QString path = writePng(dir, QStringLiteral("kept.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        const QSize box(180, 120);
        const QSize before = memo.sizeOf(path, box);
        QCOMPARE(memo.get(path, box).size(), before);

        QVERIFY(QFile::remove(path));
        const QImage again = memo.get(path, box);
        QVERIFY2(!again.isNull(), "命中备忘：文件删了也还拿得到解过的那一份");
        QCOMPARE(again.size(), before);
        QCOMPARE(memo.sizeOf(path, box), before); // 尺寸也记着（否则又得去读一次头）
        QDir(dir).removeRecursively();
    }

    /// 读不出来时两条路都**说得出"没有"**：无效尺寸（卡片据此跳过这一项）与空位图
    /// （只铺底色）——与今天"解出来是空位图就跳过"是同一条路。
    void unreadableAndMissingFilesReportNothing()
    {
        const QString dir = makeTempDir(QStringLiteral("bad"));
        const QString missing = dir + QStringLiteral("/not-there.png");
        const QString garbage = dir + QStringLiteral("/garbage.png");
        {
            QFile file(garbage);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArrayLiteral("this is not a png"));
        }

        ImageThumbnailMemo memo;
        const QSize box(180, 120);
        for (const QString &path : {missing, garbage}) {
            QVERIFY2(!memo.sizeOf(path, box).isValid(), qPrintable(path));
            QVERIFY2(memo.get(path, box).isNull(), qPrintable(path));
        }
        QVERIFY(!memo.sizeOf(QString(), box).isValid());
        QVERIFY(memo.get(QString(), box).isNull());
        QDir(dir).removeRecursively();
    }

    /// 探针读的那几个数（`--debug-timeline-mem`）：**解了几张、备忘里几条、占多少字节、
    /// 读过头几个路径**。它们要能把"摆"与"画"分开——只问尺寸不解像素，所以 `sourceCount`
    /// 涨而 `decodes/entryCount` 不涨；解过之后三个数才一起涨。
    void cacheStatsSeparateSizingFromDecoding()
    {
        const QString dir = makeTempDir(QStringLiteral("stats"));
        const QString path = writePng(dir, QStringLiteral("stats.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        QCOMPARE(memo.decodes(), 0);
        QCOMPARE(memo.entryCount(), 0);
        QCOMPARE(memo.usedBytes(), 0);
        QCOMPARE(memo.sourceCount(), 0);

        const QSize box(180, 120);
        QVERIFY(memo.sizeOf(path, box).isValid());
        QCOMPARE(memo.sourceCount(), 1); // 读文件头：只记尺寸，不动像素
        QCOMPARE(memo.decodes(), 0);
        QCOMPARE(memo.entryCount(), 0);

        QVERIFY(!memo.get(path, box).isNull());
        QCOMPARE(memo.decodes(), 1);
        QCOMPARE(memo.entryCount(), 1);
        QVERIFY(memo.usedBytes() > 0);

        // 命中备忘：不再解、不再增条目
        QVERIFY(!memo.get(path, box).isNull());
        QCOMPARE(memo.decodes(), 1);
        QCOMPARE(memo.entryCount(), 1);
        QDir(dir).removeRecursively();
    }

    /// **总预算按字节生效，且先淘汰最久没用的**（ADR-0087）：把账本压到两张半图，插第三张
    /// 时被淘汰的必须是"中间用过又放下的"那一张——再问它要重解，另一张仍然命中。
    void budgetIsBytesAndEvictsTheLeastRecentlyUsed()
    {
        const QString dir = makeTempDir(QStringLiteral("budget"));
        const QSize box(180, 120);
        const QString a = writePng(dir, QStringLiteral("a.png"), QSize(400, 300));
        const QString b = writePng(dir, QStringLiteral("b.png"), QSize(400, 300));
        const QString c = writePng(dir, QStringLiteral("c.png"), QSize(400, 300));
        QVERIFY(!a.isEmpty() && !b.isEmpty() && !c.isEmpty());

        MediaBudget budget; // 先按默认上界插一张，量出它真正占多少字节
        ImageThumbnailMemo memo(&budget);
        QVERIFY(!memo.get(a, box).isNull());
        const qsizetype oneImage = memo.usedBytes();
        QVERIFY(oneImage > 0);
        budget.setMaxBytes(oneImage * 2 + oneImage / 2); // 两张半：第三张一定挤出最久没用的

        QVERIFY(!memo.get(b, box).isNull());
        QVERIFY(!memo.get(a, box).isNull()); // A 刚用过 → B 变成最久没用
        QVERIFY(!memo.get(c, box).isNull());
        QVERIFY2(memo.usedBytes() <= budget.maxBytes(), "占用不得超过共享账本的上界");
        QCOMPARE(memo.decodes(), 3);

        QVERIFY(!memo.get(b, box).isNull()); // B 被淘汰：重解一次（它回来时又会挤出当时最久的那张）
        QCOMPARE(memo.decodes(), 4);
        QVERIFY2(memo.usedBytes() <= budget.maxBytes(), "重解之后仍不得超过上界");

        QDir(dir).removeRecursively();
    }

    /// 路径表（`m_sources`）有**条数上界**（ADR-0087）：真实数据只有几十条，但表本身不再无界。
    void sourceTableIsBounded()
    {
        ImageThumbnailMemo memo;
        const QSize box(180, 120);
        const QString dir = QDir::tempPath() + QStringLiteral("/jiwei-imthumb-bounded");
        for (int i = 0; i < int(ImageThumbnailMemo::kMaxPathEntries) + 64; ++i) {
            memo.sizeOf(dir + QStringLiteral("/missing-%1.png").arg(i), box);
        }
        QCOMPARE(memo.sourceCount(), ImageThumbnailMemo::kMaxPathEntries);
    }

    /// 三处渲染点的框不同（卡片 180x120 / 待存预览 / 编辑卡）：同一个文件按不同框问，
    /// 各拿各的——否则一处会把另一处的尺寸当成自己的。
    void differentBoxesAreNotConflated()
    {
        const QString dir = makeTempDir(QStringLiteral("boxes"));
        const QString path = writePng(dir, QStringLiteral("wide.png"), QSize(800, 400));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        QCOMPARE(memo.sizeOf(path, QSize(180, 120)), QSize(180, 90));
        QCOMPARE(memo.sizeOf(path, QSize(120, 80)), QSize(120, 60));
        QCOMPARE(memo.get(path, QSize(120, 80)).size(), QSize(120, 60));
        QCOMPARE(memo.get(path, QSize(180, 120)).size(), QSize(180, 90));
        QDir(dir).removeRecursively();
    }

    /// 候选 09：异步请求解码一次、回到 UI 线程的回调拿到位图；第二次命中备忘不再解。
    /// 判据是 `syncDecodes() == 0`——板卡走这条路之后，绘制线程一次像素解码都没有。
    void asyncRequestDecodesOnceAndRemembers()
    {
        const QString dir = makeTempDir(QStringLiteral("async"));
        const QSize box(180, 120);
        const QString path = writePng(dir, QStringLiteral("async.png"), QSize(400, 300));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        QImage delivered;
        int callbacks = 0;
        const quint64 token = memo.request(path, box, [&](const QImage &image) {
            delivered = image;
            ++callbacks;
        });
        QVERIFY(token != 0);
        QVERIFY(waitUntil([&]() { return callbacks == 1; }));
        QVERIFY(!delivered.isNull());
        QCOMPARE(delivered.size(), memo.sizeOf(path, box));
        QCOMPARE(memo.decodes(), 1);
        QCOMPARE(memo.syncDecodes(), 0);
        QCOMPARE(memo.requestedCount(), 1);
        QCOMPARE(memo.entryCount(), 1);
        QVERIFY(!memo.busy());

        // 命中备忘：当场回调、返回 0，不再解一次。
        QImage again;
        QCOMPARE(memo.request(path, box, [&](const QImage &image) { again = image; }), quint64(0));
        QCOMPARE(again.size(), delivered.size());
        QCOMPARE(memo.decodes(), 1);
        QCOMPARE(memo.requestedCount(), 2);
        QDir(dir).removeRecursively();
    }

    /// 同一 `(路径, 框)` 的并发请求共享一次解码（结果相同、总解码数仍是 1）。
    void asyncRequestsForTheSameKeyShareOneDecode()
    {
        const QString dir = makeTempDir(QStringLiteral("coalesce"));
        const QSize box(180, 120);
        const QString path = writePng(dir, QStringLiteral("same.png"), QSize(800, 600));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        int callbacks = 0;
        memo.request(path, box, [&](const QImage &) { ++callbacks; });
        memo.request(path, box, [&](const QImage &) { ++callbacks; });
        QVERIFY(waitUntil([&]() { return callbacks == 2; }));
        QCOMPARE(memo.decodes(), 1);
        QCOMPARE(memo.entryCount(), 1);
        QCOMPARE(memo.requestedCount(), 2);
        QDir(dir).removeRecursively();
    }

    /// 取消未送达的请求：回调不再被调用，结果仍可记进备忘（同一张图的下一次请求
    /// 命中它、不必重解）——与视频那一份"取消只摘回调"同一条。
    void cancelDropsOnlyTheCallback()
    {
        const QString dir = makeTempDir(QStringLiteral("cancel"));
        const QSize box(180, 120);
        const QString path = writePng(dir, QStringLiteral("large.png"), QSize(2400, 1800));
        QVERIFY(!path.isEmpty());

        ImageThumbnailMemo memo;
        bool delivered = false;
        const quint64 token = memo.request(path, box, [&](const QImage &) { delivered = true; });
        QVERIFY(token != 0);
        QVERIFY(memo.cancel(token));
        QCOMPARE(memo.cancelledCount(), 1);
        QVERIFY(waitUntil([&]() { return !memo.busy(); }));
        QVERIFY2(!delivered, "取消之后回调不能再被调用");
        // 已经开始的解码仍进备忘（或还没开始被跳过）——两种都不影响"下一次不重复解"。
        QVERIFY(memo.decodes() <= 1);
        QDir(dir).removeRecursively();
    }

    /// 文件读不出来：异步回调给空位图、不记位图；路径表记下无效尺寸，第二次请求
    /// 直接当场说"没有"，不再排解码。
    void asyncFailureIsReportedAndTheHeaderIsReadOnce()
    {
        const QString dir = makeTempDir(QStringLiteral("asyncbad"));
        const QString missing = dir + QStringLiteral("/not-there.png");
        const QSize box(180, 120);

        ImageThumbnailMemo memo;
        int callbacks = 0;
        QImage delivered;
        memo.request(missing, box, [&](const QImage &image) {
            delivered = image;
            ++callbacks;
        });
        QVERIFY(waitUntil([&]() { return callbacks == 1; }));
        QVERIFY(delivered.isNull());
        QCOMPARE(memo.entryCount(), 0);
        QCOMPARE(memo.sourceCount(), 1);
        QCOMPARE(memo.syncDecodes(), 0);
        const int decodesAfterFailure = memo.decodes();

        QCOMPARE(memo.request(missing, box, [&](const QImage &) { ++callbacks; }), quint64(0));
        QCOMPARE(callbacks, 2);
        QCOMPARE(memo.decodes(), decodesAfterFailure);
        QDir(dir).removeRecursively();
    }
};

QTEST_MAIN(ImageThumbnailMemoTest)
#include "ImageThumbnailMemoTest.moc"
