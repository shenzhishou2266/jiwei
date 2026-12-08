// 附件区的**纯口径**（架构审查候选 5 / `windows/AttachmentArea.h`）的测试。
//
// 这一层判错的两类后果都是**静默的**：
//   - 一项放错了组（丢了的图留在缩略图排里、语音进了缩略图排）——界面上是"看着像文件还在"，
//     不报错；
//   - 顺序丢了（分组之后各按各的顺序）——"组内顺序 = 添加顺序"（规格第 15 条）当场失效，
//     表现成"同一张卡片与它的编辑态行序不一样"。
// 所以这两个文件里每一条分组判据都有测试。
//
// 装配（真的建控件、点开的默认行为、溢出）不在这里：它在 `controls/AttachmentAreaView.h`
// 那一侧，app 侧由探针守（与 `AttachmentPipeline.h` 同一条分工）。
#include "windows/AttachmentArea.h"

#include <QTest>

using namespace jiwei;
using namespace jiwei::attachment_area;

namespace
{
using attachment_file_facts::Facts;

/// 这一层只关心"在不在"，大小对这些分组判据没有意义：给一个在/不在的事实。
Facts present(qint64 size = 1024)
{
    return attachment_file_facts::present(size);
}

Facts missing()
{
    return attachment_file_facts::missing();
}

TimelineAttachment image(const QString &path)
{
    return TimelineAttachment{AttachmentKind::kImage, path};
}

TimelineAttachment video(const QString &path)
{
    return TimelineAttachment{AttachmentKind::kVideo, path};
}

TimelineAttachment voice(const QString &path)
{
    return TimelineAttachment{AttachmentKind::kVoice, path};
}

TimelineAttachment other(const QString &path)
{
    return TimelineAttachment{AttachmentKind::kOther, path};
}

/// 组的"可比较投影"：类别 + 路径（+ 丢失标记）。`Entry` 带位图与回调，不能整项 QCOMPARE，
/// 而这一层要钉的正是"哪一项在哪一组、什么顺序"。
QStringList projection(const QList<Entry> &entries)
{
    QStringList result;
    result.reserve(entries.size());
    for (const Entry &entry : entries) {
        result << QStringLiteral("%1:%2%3")
                      .arg(entry.kind)
                      .arg(entry.path,
                           entry.file.exists ? QString() : QStringLiteral("(missing)"));
    }
    return result;
}
} // namespace

class AttachmentAreaTest : public QObject
{
    Q_OBJECT

private slots:
    /// 已存项：字段原样带过去，两个动作原样带过去（回调是调用方的，plan 只搬运）。
    void entryOfAttachmentCarriesFieldsAndActions()
    {
        bool removed = false;
        bool relocated = false;
        const Entry entry = entryOfAttachment(image(QStringLiteral("images/a.png")), missing(),
                                              [&removed]() { removed = true; },
                                              [&relocated]() { relocated = true; });
        QCOMPARE(entry.kind, AttachmentKind::kImage);
        QVERIFY(entry.origin == Origin::Stored);
        QCOMPARE(entry.path, QStringLiteral("images/a.png"));
        QVERIFY(!entry.file.exists);
        QCOMPARE(entry.file.size, qint64(-1));
        QVERIFY(entry.image.isNull());
        entry.onRemove();
        entry.onRelocate();
        QVERIFY(removed);
        QVERIFY(relocated);

        // 引用型（视频）与其它文件同一形状；不装回调 = 界面上没有那一项
        const Entry bare = entryOfAttachment(video(QStringLiteral("D:/影片/a.mp4")), present());
        QVERIFY(!bare.onRemove);
        QVERIFY(!bare.onRelocate);
        QVERIFY(bare.file.exists);
        QCOMPARE(bare.file.size, qint64(1024));
    }

    /// 待存项：出处 = 待存、位图随项带着、**没有重新定位**（刚挑进来的东西指回新位置没有意义）。
    void entryOfPendingCarriesBitmapAndNoRelocate()
    {
        QImage bitmap(3, 2, QImage::Format_ARGB32);
        bitmap.fill(Qt::red);
        PendingAttachment pending = pendingImage(bitmap);
        bool removed = false;
        const Entry entry = entryOfPending(pending, [&removed]() { removed = true; });
        QCOMPARE(entry.kind, AttachmentKind::kImage);
        QVERIFY(entry.origin == Origin::Pending);
        QVERIFY(entry.path.isEmpty());
        QVERIFY(entry.file.exists); // 待存恒真（真的丢了由装配那一侧建行前量出来）
        QCOMPARE(entry.file.size, qint64(-1)); // 大小还没量：建行之前由装配那一侧补
        QCOMPARE(entry.image.cacheKey(), bitmap.cacheKey());
        // 候选 05b：待存项在缩略图排里的稳定键（token），不是"第几项"。
        QCOMPARE(entry.key, pendingAttachmentKey(pending));
        QVERIFY(!entry.key.isEmpty());
        QVERIFY(!entry.onRelocate);
        entry.onRemove();
        QVERIFY(removed);
    }

    /// 大案：**丢了的任何类别都进行**、图片/视频（文件还在）进缩略图排、语音与其它文件进行，
    /// 而**两组的组内顺序都是输入顺序**（规格第 15 条）。
    ///
    /// 这里同时钉住上一版的两种分家：
    ///   - 卡片此前把行排成"先所有文件行、再所有播放条"——本测试里"其它文件"与"语音"交错，
    ///     顺序必须原样保留；
    ///   - 编辑卡此前自行重判存在性——现在只有 `plan` 一份判据。
    void planSplitsThumbnailsAndRowsInAddOrder()
    {
        const QList<Entry> entries{
            entryOfAttachment(image(QStringLiteral("images/gone.png")), missing()), // 图丢 → 行
            entryOfAttachment(image(QStringLiteral("images/ok.png")), present()),   // 图在 → 缩略图
            entryOfAttachment(video(QStringLiteral("D:/影片/ok.mp4")), present()),  // 视频在 → 缩略图
            entryOfAttachment(video(QStringLiteral("D:/影片/gone.mp4")), missing()), // 视频丢 → 行
            entryOfAttachment(other(QStringLiteral("D:/文档/ok.pdf")), present()),   // 其它 → 行
            entryOfAttachment(voice(QStringLiteral("recordings/ok.m4a")), present()), // 语音 → 行
            entryOfAttachment(other(QStringLiteral("D:/文档/gone.pdf")), missing()), // 其它丢 → 行
            entryOfAttachment(voice(QStringLiteral("recordings/gone.m4a")), missing()), // 语音丢 → 行
        };
        const Plan split = plan(entries);

        QCOMPARE(projection(split.thumbnails),
                 QStringList({QStringLiteral("0:images/ok.png"), QStringLiteral("1:D:/影片/ok.mp4")}));
        // 行的顺序 = 添加顺序（其它文件与语音交错，原样保留）
        QCOMPARE(projection(split.rows),
                 QStringList({QStringLiteral("0:images/gone.png(missing)"),
                              QStringLiteral("1:D:/影片/gone.mp4(missing)"),
                              QStringLiteral("3:D:/文档/ok.pdf"),
                              QStringLiteral("2:recordings/ok.m4a"),
                              QStringLiteral("3:D:/文档/gone.pdf(missing)"),
                              QStringLiteral("2:recordings/gone.m4a(missing)")}));
        // 一项只在一处出现
        QCOMPARE(split.thumbnails.size() + split.rows.size(), entries.size());

        // 一个附件都没有 / 全都还在：没有丢失项，缩略图排照旧
        QVERIFY(plan({}).thumbnails.isEmpty());
        QVERIFY(plan({}).rows.isEmpty());
        const Plan allThere = plan({entryOfAttachment(image(QStringLiteral("images/ok.png")), present())});
        QVERIFY(allThere.rows.isEmpty());
        QCOMPARE(allThere.thumbnails.size(), 1);
    }

    /// 出处与存在事实**互相独立**：待存图片进缩略图排、待存语音进行；已存丢失的图片进行。
    /// 编辑卡那种"已存 + 待存混排"的列表因此按同一套口径分（已存在前、待存在后 = 输入顺序）。
    void pendingAndStoredMixThroughTheSamePlan()
    {
        QImage bitmap(4, 4, QImage::Format_ARGB32);
        bitmap.fill(Qt::blue);
        const Plan split = plan({entryOfAttachment(image(QStringLiteral("images/ok.png")), present()),
                                 entryOfPending(pendingImage(bitmap)),
                                 entryOfPending(pendingReference(AttachmentKind::kVoice,
                                                                 QStringLiteral("recordings/new.m4a"))),
                                 entryOfAttachment(other(QStringLiteral("D:/文档/ok.pdf")), present())});
        // 待存图片有条目没路径（位图随项带着）→ 缩略图排；待存语音与已存其它文件 → 行
        QCOMPARE(projection(split.thumbnails),
                 QStringList({QStringLiteral("0:images/ok.png"), QStringLiteral("0:")}));
        QVERIFY(split.thumbnails.at(0).origin == Origin::Stored);
        QVERIFY(split.thumbnails.at(1).origin == Origin::Pending);
        QVERIFY(!split.thumbnails.at(1).image.isNull());
        QCOMPARE(projection(split.rows), QStringList({QStringLiteral("2:recordings/new.m4a"),
                                                     QStringLiteral("3:D:/文档/ok.pdf")}));
        QVERIFY(split.rows.at(0).origin == Origin::Pending);
    }

    /// **文件在、但缩略图头读不出**：坏图片进行区（`ImageStrip` 建不出它）；坏视频仍留在
    /// 缩略图排（固定 16:9 兜底 + 播放路径，ADR-0033 / 0047 / 0059）。
    ///
    /// 这是架构审查候选 03 的缺陷现场：从前 `plan()` 只看 `file.exists`，坏图片被放进
    /// 缩略图组；`ImageStrip` 又建不出它，于是卡片上整张附件静默消失。现在 `Entry` 带着
    /// "几何问过没有 + 本体尺寸"，与卡片计划读同一份判据。
    void measuredUnreadableImagesBecomeRowsButBadVideosStayThumbnails()
    {
        const QList<Entry> entries{
            entryOfAttachment(image(QStringLiteral("images/ok.png")), present(), {}, {}, true,
                              QSize(160, 120)),
            entryOfAttachment(image(QStringLiteral("images/broken.png")), present(), {}, {}, true,
                              QSize()),
            entryOfAttachment(video(QStringLiteral("D:/影片/broken.mp4")), present(), {}, {}, true,
                              QSize()),
            entryOfAttachment(video(QStringLiteral("D:/影片/ok.mp4")), present(), {}, {}, true,
                              QSize(180, 101)),
        };
        const Plan split = plan(entries);
        QCOMPARE(projection(split.thumbnails),
                 QStringList({QStringLiteral("0:images/ok.png"),
                              QStringLiteral("1:D:/影片/broken.mp4"),
                              QStringLiteral("1:D:/影片/ok.mp4")}));
        QCOMPARE(projection(split.rows),
                 QStringList({QStringLiteral("0:images/broken.png")}));
        QCOMPARE(split.thumbnails.size() + split.rows.size(), entries.size());
    }

    /// plan 只搬运、不丢动作：分好组之后，每一项自己的回调仍能按项取到、点得响。
    void planKeepsPerItemActions()
    {
        QStringList calls;
        const QList<Entry> entries{
            entryOfAttachment(image(QStringLiteral("images/a.png")), present(),
                              [&calls]() { calls << QStringLiteral("thumb"); }),
            entryOfAttachment(voice(QStringLiteral("recordings/b.m4a")), present(),
                              [&calls]() { calls << QStringLiteral("row"); }),
        };
        const Plan split = plan(entries);
        QCOMPARE(split.thumbnails.size(), 1);
        QCOMPARE(split.rows.size(), 1);
        split.thumbnails.at(0).onRemove();
        split.rows.at(0).onRemove();
        QCOMPARE(calls, QStringList({QStringLiteral("thumb"), QStringLiteral("row")}));
    }
};

QTEST_APPLESS_MAIN(AttachmentAreaTest)

#include "AttachmentAreaTest.moc"
