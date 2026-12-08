// 时间线筛选/排序纯函数的测试。
//
// 这是本工程 app/ 下的第一个 C++ 测试目标（此前只有 jiwei 与 jiwei-ffi-check）。
// 覆盖的是「条目该显示却不显示」这类**静默**错误——截图探针能看出窗口长什么样，
// 但看不出四条筛选判定的临界值对不对。
//
// 日期断言用本地时间表达式而不是硬编码 epoch：时区/夏令时变了也不会假失败。

#include "windows/AttachmentRows.h"
#include "windows/RowHeight.h"
#include "windows/TimelineRows.h"

#include <QDateTime>
#include <QImage>
#include <QTest>

namespace jiwei
{
namespace
{
/// 某天 00:00:00 的 epoch 秒（本地时区）。
qint64 dayStart(int year, int month, int day)
{
    return QDateTime(QDate(year, month, day), QTime(0, 0)).toSecsSinceEpoch();
}

/// 某天 23:59:59 的 epoch 秒（本地时区）。
qint64 dayEnd(int year, int month, int day)
{
    return QDateTime(QDate(year, month, day), QTime(23, 59, 59)).toSecsSinceEpoch();
}

TimelineRow row(int index, qint64 timestamp, const QString &content, int type)
{
    TimelineRow item;
    item.index = index;
    item.timestamp = timestamp;
    item.content = content;
    item.type = type;
    return item;
}

TimelineAttachment attachment(int kind, const QString &path)
{
    return TimelineAttachment{kind, path};
}

attachment_rows::Facts readableBody(const QSize &body)
{
    attachment_rows::Facts facts;
    facts.exists = true;
    facts.readiness = attachment_rows::Readiness::Readable;
    facts.body = body;
    return facts;
}

attachment_rows::Facts unreadablePresent()
{
    attachment_rows::Facts facts;
    facts.exists = true;
    facts.readiness = attachment_rows::Readiness::Unreadable;
    return facts;
}

attachment_rows::Facts missingFile()
{
    return attachment_rows::Facts{}; // exists=false
}

/// 按 `rowHeightFromText()` 的同一条加法，把 `AttachmentRows` 的结果变成"这一行多高"。
/// 只用来断言"坏图片没有幽灵高度"：缩略图排按计划里的形状估，行数按计划里的 rows 数。
int estimatedHeightOf(const attachment_rows::Plan &plan, int stripWidth)
{
    const QSize box(180, 120);
    row_height::VisibleParts parts;
    parts.stripWidth = stripWidth;
    for (const attachment_geometry::Item &item : plan.thumbnails) {
        parts.thumbnailBodies.append(attachment_geometry::estimatedBody(item, box));
    }
    parts.attachmentRows = plan.rowCount();
    parts.hasMoreLink = false;
    return row_height::rowHeight(parts);
}
} // namespace

class TimelineRowsTest : public QObject
{
    Q_OBJECT

private:
    /// 覆盖**四类** + 跨越三天的固定数据，index 与时间戳顺序刻意不一致
    /// （这样"筛出来的是哪些行"与"排序后什么顺序"是两件能分开断言的事）。
    QList<TimelineRow> m_rows;

private slots:
    void init()
    {
        m_rows = {
            row(0, dayStart(2024, 6, 10) + 9 * 3600, QStringLiteral("写文档"), TimelineKind::kRecord),
            row(1, dayStart(2024, 6, 10) + 14 * 3600, QStringLiteral("为什么登录会掉"), TimelineKind::kThought),
            row(2, dayStart(2024, 6, 11) + 10 * 3600, QStringLiteral("完成了 25 分钟"), TimelineKind::kSystem),
            row(3, dayStart(2024, 6, 12) + 16 * 3600, QStringLiteral("文档补图"), TimelineKind::kRecord),
            row(4, dayStart(2024, 6, 12) + 20 * 3600, QStringLiteral("就用 QScrollArea"), TimelineKind::kDecision),
            row(5, dayStart(2024, 6, 13) + 8 * 3600, QStringLiteral("部署脚本写完"), TimelineKind::kSystem),
        };
    }

    void emptyFilterKeepsEveryRow()
    {
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, TimelineFilter());
        QCOMPARE(visible.size(), 6);
    }

    /// 窗口现在只取**下标**（少复制整行）；下标口径必须与整行版逐项相同：同样筛出哪些行、
    /// 同样稳定排序（升/降序、同一时间戳）——否则"少复制一次"会把顺序或成员悄悄改掉。
    void visibleIndexesAgreeWithVisibleRows()
    {
        QList<TimelineRow> rows = m_rows;
        // 同一时间戳的两条：稳定排序在两种方向下都保持输入顺序。
        rows << row(6, rows.at(1).timestamp, QStringLiteral("同一秒的第二条"), TimelineKind::kRecord);
        rows << row(7, rows.at(1).timestamp, QStringLiteral("同一秒的第三条"), TimelineKind::kThought);

        QList<TimelineFilter> filters;
        filters << TimelineFilter();
        filters << TimelineFilter{.descending = false};
        filters << TimelineFilter{.type = TimelineKind::kRecord};
        filters << TimelineFilter{.search = QStringLiteral("文档")};
        filters << TimelineFilter{.search = QStringLiteral("文档"), .descending = false};
        filters << TimelineFilter{.startDate = QDate(2024, 6, 11),
                                  .endDate = QDate(2024, 6, 12)};
        filters << TimelineFilter{.type = TimelineKind::kSystem,
                                  .startDate = QDate(2024, 6, 13)};

        for (const TimelineFilter &filter : filters) {
            const QList<TimelineRow> whole = visibleTimelineRows(rows, filter);
            const QList<int> indexes = visibleTimelineIndexes(rows, filter);
            QCOMPARE(indexes.size(), whole.size());
            for (int i = 0; i < indexes.size(); ++i) {
                const int index = indexes.at(i);
                QVERIFY(index >= 0 && index < rows.size());
                QCOMPARE(rows.at(index).index, whole.at(i).index);
                QCOMPARE(rows.at(index).timestamp, whole.at(i).timestamp);
                QCOMPARE(rows.at(index).content, whole.at(i).content);
            }
        }
    }

    /// 行的稳定身份：`index` 不能当键（增删一条后面的行就整批移位），
    /// 而"时间戳 + 分类 + 内容 + 附件"在真实数据里唯一。逐行增量更新就靠它决定
    /// "这一行还是不是原来那一行控件"。
    void rowKeyIsStableAcrossIndexShifts()
    {
        // 同一条记录、下标不同（模拟它前面被删了一条）→ 键必须相同。
        // 带附件也照样：身份与它在列表里的位置无关。
        TimelineRow before =
            row(3, dayStart(2024, 6, 11) + 10 * 3600, QStringLiteral("评审代码"), TimelineKind::kSystem);
        before.attachments = imageAttachments({QStringLiteral("images/a.png")});
        TimelineRow after = before;
        after.index = 2;
        QCOMPARE(timelineRowKey(before), timelineRowKey(after));

        // 稳定 id 不参与键：它是分析板引用的身份，行控件复用仍按内容判。
        TimelineRow withId = after;
        withId.id = QStringLiteral("entry-abc");
        QCOMPARE(timelineRowKey(after), timelineRowKey(withId));

        // 内容/分类/时间任一变化 → 键必须不同（否则会拿错行的数据去刷另一行）
        TimelineRow edited = after;
        edited.content = QStringLiteral("评审代码（改过）");
        QVERIFY(timelineRowKey(edited) != timelineRowKey(after));
        edited = after;
        edited.type = TimelineKind::kDecision;
        QVERIFY(timelineRowKey(edited) != timelineRowKey(after));
        edited = after;
        edited.timestamp += 1;
        QVERIFY(timelineRowKey(edited) != timelineRowKey(after));

        // 全量数据里键唯一
        QSet<QString> keys;
        for (const TimelineRow &item : m_rows) {
            keys.insert(timelineRowKey(item));
        }
        QCOMPARE(keys.size(), m_rows.size());
    }

    /// **附件是身份的一部分**（规格第 22 条 / ADR-0031）：内容一个字都没改，只把附件加一张、
    /// 删一张、换一类、换个顺序，身份就必须变——否则界面把那一行当成"还是原来那一行"直接
    /// 复用，编辑卡里的缩略图当场不更新（ADR-0013 §8.5.1 那个缺陷的余波）。
    /// 这条同时钉住"不再需要那个布尔补丁"：附件变了，身份判据自己看得出来。
    void rowKeyIncludesAttachments()
    {
        TimelineRow base = row(0, dayStart(2024, 6, 12) + 16 * 3600, QStringLiteral("文档补图"),
                               TimelineKind::kRecord);
        const QString withoutAttachments = timelineRowKey(base);

        // 一张附件都没有 → 加一张图：身份变（这一条就是编辑卡里"插入图片当场出现"的判据）
        base.attachments = imageAttachments({QStringLiteral("images/a.png")});
        const QString withOne = timelineRowKey(base);
        QVERIFY2(withOne != withoutAttachments, "加了附件身份却没变");

        // 再加一张 → 又变
        base.attachments =
            imageAttachments({QStringLiteral("images/a.png"), QStringLiteral("images/b.png")});
        const QString withTwo = timelineRowKey(base);
        QVERIFY(withTwo != withOne);

        // 删掉一张（回到只有 a）→ 与"只有 a"那次相同，与"a+b"不同
        // （这一条就是"点缩略图 ✕ 当场消失"的判据）
        base.attachments = imageAttachments({QStringLiteral("images/a.png")});
        QCOMPARE(timelineRowKey(base), withOne);
        QVERIFY(timelineRowKey(base) != withTwo);

        // 只换类别、路径不变 → 身份也得变（类别是附件的一部分）
        base.attachments = {TimelineAttachment{AttachmentKind::kOther, QStringLiteral("images/a.png")}};
        QVERIFY(timelineRowKey(base) != withOne);

        // 只换路径 → 变
        base.attachments = imageAttachments({QStringLiteral("images/c.png")});
        QVERIFY(timelineRowKey(base) != withOne);

        // **顺序也是身份**（附件按添加顺序排，规格第 15 条）：两张图对调 → 变
        const QList<TimelineAttachment> forward =
            imageAttachments({QStringLiteral("images/a.png"), QStringLiteral("images/b.png")});
        const QList<TimelineAttachment> reversed =
            imageAttachments({QStringLiteral("images/b.png"), QStringLiteral("images/a.png")});
        TimelineRow ordered = row(0, 100, QStringLiteral("正文"), TimelineKind::kRecord);
        ordered.attachments = forward;
        TimelineRow reordered = ordered;
        reordered.attachments = reversed;
        QVERIFY(timelineRowKey(ordered) != timelineRowKey(reordered));
    }

    /// 身份串必须**无歧义**：内容里带换行、甚至带一行看起来就像"附件项"的文字，
    /// 也不能与"内容短一点 + 真有那个附件"撞成同一个键——撞了就会把另一行的控件拿来用
    /// （静默显示错行）。所以附件块前写着条数、内容放在最后一段。
    void rowKeyDoesNotConfuseContentWithAttachments()
    {
        const TimelineRow plain = row(0, 100, QStringLiteral("0,images/a.png"), TimelineKind::kRecord);
        TimelineRow attached = row(0, 100, QString(), TimelineKind::kRecord);
        attached.attachments = imageAttachments({QStringLiteral("images/a.png")});
        QVERIFY(timelineRowKey(plain) != timelineRowKey(attached));

        // 多行内容里的一行长得像附件项
        const TimelineRow multiline =
            row(0, 100, QStringLiteral("正文\n0,images/a.png"), TimelineKind::kRecord);
        TimelineRow multilineAttached = row(0, 100, QStringLiteral("正文"), TimelineKind::kRecord);
        multilineAttached.attachments = imageAttachments({QStringLiteral("images/a.png")});
        QVERIFY(timelineRowKey(multiline) != timelineRowKey(multilineAttached));
    }

    /// 便宜估高的缓存键只认"会改变行高"的输入：正文、时间戳、分类、附件（类别/路径/顺序）。
    ///
    /// 窗口按 `m_rows` 位置惰性缓存这个摘要，搜索/切筛选时直接复用；如果漏掉上面任一项，
    /// 内容改过的那一行会继续用旧高度（卡片被压扁或底下空一截），所以逐项钉住。下标与 id
    /// 不参与：增删会让下标整批移位，id 只服务分析板。
    void cheapHeightDigestTracksTheInputs()
    {
        TimelineRow base = row(0, 1000, QStringLiteral("正文"), TimelineKind::kRecord);
        base.attachments = {TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")}};
        const quint64 seed = timelineCheapHeightDigest(base);

        TimelineRow ignored = base;
        ignored.index = 99; // 位置/下标变化不该让缓存失效
        ignored.id = QStringLiteral("entry-abc");
        QCOMPARE(timelineCheapHeightDigest(ignored), seed);

        TimelineRow content = base;
        content.content += QStringLiteral("（改过）");
        QVERIFY(timelineCheapHeightDigest(content) != seed);

        TimelineRow timestamp = base;
        timestamp.timestamp += 1;
        QVERIFY(timelineCheapHeightDigest(timestamp) != seed);

        TimelineRow type = base;
        type.type = TimelineKind::kDecision;
        QVERIFY(timelineCheapHeightDigest(type) != seed);

        TimelineRow kind = base;
        kind.attachments = {TimelineAttachment{AttachmentKind::kOther, QStringLiteral("images/a.png")}};
        QVERIFY(timelineCheapHeightDigest(kind) != seed);

        TimelineRow path = base;
        path.attachments = {TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/b.png")}};
        QVERIFY(timelineCheapHeightDigest(path) != seed);

        TimelineRow order = base;
        order.attachments = {
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/b.png")},
        };
        TimelineRow reversed = order;
        reversed.attachments = {order.attachments.at(1), order.attachments.at(0)};
        QVERIFY(timelineCheapHeightDigest(order) != timelineCheapHeightDigest(reversed));
    }

    /// 候选 11：展开态按**便宜估高摘要**做身份（`QSet<quint64>`），不是 `timelineRowKey`。
    ///
    /// 这条钉住"等价口径"：两条内容/时间戳/分类/附件完全相同的记录共享展开态。它与
    /// `m_cheapHeightCache` 用的是同一份摘要，所以"共享展开"不引入新的身份概念；下标与 id
    /// 不参与（增删、板引用都不该让展开态换人）。这也是窗口**不再为 20k 行造 QString** 的前提。
    void identicalRowsShareTheExpansionKey()
    {
        TimelineRow first = row(0, 1000, QStringLiteral("同样的正文"),
                                TimelineKind::kRecord);
        TimelineRow second = first;
        second.index = 42;
        second.id = QStringLiteral("entry-other");
        const quint64 firstKey = timelineCheapHeightDigest(first);
        const quint64 secondKey = timelineCheapHeightDigest(second);
        QCOMPARE(secondKey, firstKey);

        QSet<quint64> expanded;
        expanded.insert(firstKey);
        QVERIFY(expanded.contains(secondKey));

        TimelineRow changed = first;
        changed.content += QStringLiteral("（改过）");
        QVERIFY(!expanded.contains(timelineCheapHeightDigest(changed)));
    }

    /// 身份串的**线上形状**：`时间戳 \n 分类 \n 附件条数 \n (类别 \n 路径 \n)… 内容`。
    ///
    /// 这一条刻意**逐字**钉住格式（而不是只断言"变没变"）：架构审查候选 05 把
    /// `QStringList + join` 改成直接拼串（少两趟分配），形状必须一个字节都不动——
    /// 键会进 `RowHost` 的池子，任何形状变化都会让"同一条记录"在升级前后对不上。
    void rowKeyKeepsItsWireShape()
    {
        TimelineRow item =
            row(0, 123, QStringLiteral("正文\n第二行"), TimelineKind::kThought);
        item.attachments = {
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/x.pdf")},
        };
        QCOMPARE(timelineRowKey(item),
                 QStringLiteral("123\n2\n2\n0\nimages/a.png\n3\nD:/x.pdf\n正文\n第二行"));
    }

    /// 附件列表 → "编辑之后的那一份"（`attachmentsAfterEdit`）：**留下的已存附件都留在原位**
    /// （顺序 = 添加顺序，规格第 15 条），新加的接在末尾，被删的消失。
    ///
    /// 这条规则**有第二个用户**：`saveEdit()` 落盘前用同一句拼最终附件。两处各自实现一遍，
    /// 改了顺序只改一处，编辑卡显示的顺序与落盘顺序就会分家。
    void attachmentsAfterEditKeepsOrder()
    {
        const QList<TimelineAttachment> stored = {
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/x.pdf")},
            TimelineAttachment{AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a")},
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/b.png")},
        };
        const TimelineAttachment a{AttachmentKind::kImage, QStringLiteral("images/a.png")};
        const TimelineAttachment b{AttachmentKind::kImage, QStringLiteral("images/b.png")};
        const TimelineAttachment other{AttachmentKind::kOther, QStringLiteral("D:/x.pdf")};
        const TimelineAttachment voice{AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a")};
        const TimelineAttachment fresh{AttachmentKind::kImage, QStringLiteral("images/new.png")};
        const TimelineAttachment video{AttachmentKind::kVideo, QStringLiteral("D:/影片/出差.mp4")};

        // 一项没动 → 逐项一模一样（别的类别不会被挪到图片后面去）
        const QList<TimelineAttachment> unchanged = attachmentsAfterEdit(stored, stored, {});
        QCOMPARE(unchanged, stored);

        // 新加一项 → 接在末尾（"添加顺序"），原来的都不动
        const QList<TimelineAttachment> added = attachmentsAfterEdit(stored, stored, {fresh, video});
        QCOMPARE(added.size(), 6);
        QCOMPARE(added.at(0), a);
        QCOMPARE(added.at(1), other);
        QCOMPARE(added.at(4), fresh);
        QCOMPARE(added.at(5), video);

        // 删掉第一张 → 别的**不移位**
        const QList<TimelineAttachment> removedFirst = attachmentsAfterEdit(stored, {other, voice, b}, {});
        QCOMPARE(removedFirst.size(), 3);
        QCOMPARE(removedFirst.at(0), other);
        QCOMPARE(removedFirst.at(1), voice);
        QCOMPARE(removedFirst.at(2), b);

        // 图片全删 → 只剩别的类别，一项不少
        const QList<TimelineAttachment> imagesGone = attachmentsAfterEdit(stored, {other, voice}, {});
        QCOMPARE(imagesGone.size(), 2);
        QCOMPARE(imagesGone.at(0), other);
        QCOMPARE(imagesGone.at(1), voice);

        // 本来没有附件 → 就是新加的那一串
        const QList<TimelineAttachment> fromNothing = attachmentsAfterEdit({}, {}, {a});
        QCOMPARE(fromNothing.size(), 1);
        QCOMPARE(fromNothing.at(0), a);

        // **同位置重复两项**（手写数据/复制出来的条目）：只在"留下的"里留一项 →
        // 结果只剩一项。按 `contains` 过一遍会把两项都留下，用户"点了 ✕ 保存后它还在"。
        const QList<TimelineAttachment> duplicated = {a, a};
        const QList<TimelineAttachment> oneRemoved = attachmentsAfterEdit(duplicated, {a}, {});
        QCOMPARE(oneRemoved.size(), 1);
        QCOMPARE(oneRemoved.at(0), a);
        QCOMPARE(attachmentsAfterEdit(duplicated, {a, a}, {}).size(), 2);
        QCOMPARE(attachmentsAfterEdit(duplicated, {}, {}).size(), 0);
    }

    /// 待存项 → 附件列表：图片用**令牌**占位（它还没有路径），引用型（视频/其它文件）
    /// 就是它的原路径。列表顺序原样保留——"顺序 = 添加顺序"（规格第 15 条）。
    void pendingAttachmentsBecomeTheRightItems()
    {
        QImage picture(4, 4, QImage::Format_ARGB32);
        picture.fill(Qt::red);
        const QList<PendingAttachment> pending = {
            pendingReference(AttachmentKind::kVideo, QStringLiteral("D:/影片/出差.mp4")),
            pendingImage(picture),
            pendingReference(AttachmentKind::kOther, QStringLiteral("D:/文档/报告.docx")),
        };
        const QList<TimelineAttachment> attachments = pendingAsAttachments(pending);
        QCOMPARE(attachments.size(), 3);
        // 视频是**引用型**：原路径原样，不复制、不改形状
        QCOMPARE(attachments.at(0),
                 (TimelineAttachment{AttachmentKind::kVideo, QStringLiteral("D:/影片/出差.mp4")}));
        // 图片还没有落盘路径 → 令牌（用构造时的稳定 token，与身份键同一个），前缀是
        // Windows 文件名不允许的控制字符，因此撞不上任何真实路径
        QCOMPARE(attachments.at(1),
                 (TimelineAttachment{AttachmentKind::kImage, pendingImageToken(pending.at(1))}));
        QVERIFY(attachments.at(1).path.startsWith(QLatin1Char('\x01')));
        QCOMPARE(attachments.at(2),
                 (TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/文档/报告.docx")}));
    }

    /// 一批位图 → 待存项（粘贴 / 从浏览器拖一张图走它）：顺序不变、位图原样带着
    /// （挂上之后"这是哪一张图"只有位图说得清，令牌也是从它算的）。
    void pendingImagesKeepOrderAndBitmaps()
    {
        QImage first(4, 4, QImage::Format_ARGB32);
        first.fill(Qt::red);
        QImage second(6, 2, QImage::Format_ARGB32);
        second.fill(Qt::blue);
        const QList<PendingAttachment> pending = pendingImages({first, second});
        QCOMPARE(pending.size(), 2);
        for (const PendingAttachment &item : pending) {
            QCOMPARE(item.kind, AttachmentKind::kImage);
            QVERIFY(item.path.isEmpty()); // 图片这一刻还没有路径（保存时才落盘）
        }
        QCOMPARE(pending.at(0).image.cacheKey(), first.cacheKey());
        QCOMPARE(pending.at(1).image.cacheKey(), second.cacheKey());
        QVERIFY(pendingImages({}).isEmpty());

        // 候选 05：原图必须原样留着（保存 / 查看器读它），预览另带一张收下时缩好的小图；
        // 小图按编辑卡 180x120 的框等比缩（400x300 → 160x120），不替换原图。
        QImage large(400, 300, QImage::Format_ARGB32);
        large.fill(Qt::green);
        const PendingAttachment scaled = pendingImage(large);
        QCOMPARE(scaled.image.cacheKey(), large.cacheKey());
        QVERIFY(!scaled.preview.isNull());
        QCOMPARE(scaled.preview.size(), QSize(160, 120));
        QVERIFY(scaled.preview.cacheKey() != large.cacheKey());
        // 比框小的图不放大（与缩略图控件 `scaled` 的"只缩不放"同一条）。
        QCOMPARE(pending.at(0).preview.size(), first.size());
    }

    /// 候选 05b：待存项的 token 是**进程内稳定身份**——同一张图挂两次 = 两项、两个 token；
    /// 复制一项 token 不变；`operator==` 的去重口径不受 token 影响（仍按图像 / 路径）。
    /// 删除回调用 `pendingAttachmentKey` 认项，列表插入 / 删除后旧键仍指向同一项。
    void pendingTokensAreStableAndDoNotChangeDedup()
    {
        QImage picture(4, 4, QImage::Format_ARGB32);
        picture.fill(Qt::red);
        const PendingAttachment first = pendingImage(picture);
        const PendingAttachment second = pendingImage(picture); // 同一张图再挂一次
        QVERIFY(first.token != 0);
        QVERIFY(first.token != second.token);
        QVERIFY(first == second); // 去重口径没变：内容相同就是"相等"
        QVERIFY(pendingAttachmentKey(first) != pendingAttachmentKey(second));

        const PendingAttachment copied = first;
        QCOMPARE(copied.token, first.token);
        QCOMPARE(pendingAttachmentKey(copied), pendingAttachmentKey(first));

        QList<PendingAttachment> pending{first, second};
        QCOMPARE(pendingIndexOfKey(pending, pendingAttachmentKey(second)), 1);
        // 在它前面插一项：旧键仍然认第二项，不跟着下标走。
        pending.insert(0, pendingReference(AttachmentKind::kOther, QStringLiteral("D:/x.pdf")));
        QCOMPARE(pendingIndexOfKey(pending, pendingAttachmentKey(second)), 2);
        // 删掉第一项：旧键仍然认它（现在在第 1 位），而不是变成"第 0 项"。
        pending.removeAt(0);
        QCOMPARE(pendingIndexOfKey(pending, pendingAttachmentKey(second)), 1);
        pending.removeAt(0);
        QCOMPARE(pendingIndexOfKey(pending, pendingAttachmentKey(second)), 0);
        pending.removeAt(0);
        QCOMPARE(pendingIndexOfKey(pending, pendingAttachmentKey(second)), -1);
    }

    /// 卡片上**按缩略图呈现**的只有图片与视频（规格第 14 条）：语音与其它文件走各自的形态，
    /// 不该混进这一排。顺序原样保留（同排混排、添加顺序）。
    void thumbnailAttachmentsKeepImagesAndVideosOnly()
    {
        const QList<TimelineAttachment> attachments = {
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
            TimelineAttachment{AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a")},
            TimelineAttachment{AttachmentKind::kVideo, QStringLiteral("D:/影片/a.mp4")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/x.pdf")},
        };
        const QList<TimelineAttachment> thumbnails = thumbnailAttachments(attachments);
        QCOMPARE(thumbnails.size(), 2);
        QCOMPARE(thumbnails.at(0), attachments.at(0));
        QCOMPARE(thumbnails.at(1), attachments.at(2));
        QVERIFY(thumbnailAttachments({}).isEmpty());
    }

    /// 卡片上**按"图标 + 文件名 + 大小"那一行呈现**的类别：只有**其它文件**（票 06）。
    ///
    /// 这里问的是"类别是不是其它文件"，**不是**"卡片上成不成一行"——两个问题分开问的理由写在
    /// `otherFileAttachments` / `isFileRowAttachmentKind` 的注释里（票 10 改了后者、没改前者）。
    void otherFileAttachmentsKeepOtherFilesOnly()
    {
        const QList<TimelineAttachment> attachments = {
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/文档/报告.docx")},
            TimelineAttachment{AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/音乐/song.mp3")},
            TimelineAttachment{AttachmentKind::kVideo, QStringLiteral("D:/影片/a.mp4")},
        };
        const QList<TimelineAttachment> files = otherFileAttachments(attachments);
        QCOMPARE(files.size(), 2);
        QCOMPARE(files.at(0), attachments.at(1)); // 顺序 = 添加顺序（组内也一样）
        QCOMPARE(files.at(1), attachments.at(3));
        QVERIFY(otherFileAttachments({}).isEmpty());

        // 两份互补：挑来的音频归"其它文件"，所以它在这一行里出现、不在缩略图排里
        QVERIFY(thumbnailAttachments(attachments).indexOf(attachments.at(3)) < 0);
        QCOMPARE(thumbnailAttachments(attachments).size() + files.size()
                     + 1, // 语音那一项不在"其它文件"里（票 10 起它是内联播放条）
                 attachments.size());
    }

    /// "卡片上**成一行**"的类别 = **其它文件**（票 06），与缩略图那一排**互补**：
    /// 同一条附件不会两处都出现。附件区的分流（`attachment_area::plan`）读的是这一条，
    /// 所以它是"卡片上到底画了哪些附件"的唯一判据。
    ///
    /// **语音不在里面**（票 10）：文件还在的语音是**内联播放条**（`isVoicePlaybackKind`），
    /// 丢了的语音才成一行（`attachment_area::plan` 把丢了的统统分到行那一处）。票 09 时期
    /// 语音也在这里，票 10 把它搬走了——这条测试因此钉住"搬走之后剩下的仍是其它文件"。
    void fileRowKindsAreOtherFilesOnly()
    {
        QVERIFY(!isFileRowAttachmentKind(AttachmentKind::kImage));
        QVERIFY(!isFileRowAttachmentKind(AttachmentKind::kVideo));
        QVERIFY(isFileRowAttachmentKind(AttachmentKind::kOther));
        QVERIFY(!isFileRowAttachmentKind(AttachmentKind::kVoice));

        // 语音的判据是**另一条**（播放条），两条合起来正好把四类分完、且互斥
        QVERIFY(isVoicePlaybackKind(AttachmentKind::kVoice));
        QVERIFY(!isVoicePlaybackKind(AttachmentKind::kOther));
        QVERIFY(!isVoicePlaybackKind(AttachmentKind::kImage));
        QVERIFY(!isVoicePlaybackKind(AttachmentKind::kVideo));

        for (int kind : {AttachmentKind::kImage, AttachmentKind::kVideo, AttachmentKind::kVoice,
                         AttachmentKind::kOther}) {
            // 两处落点互斥：一项要么上缩略图排、要么成一行、要么是播放条，不会两处都画
            QVERIFY2(!(isThumbnailAttachmentKind(kind) && isFileRowAttachmentKind(kind)),
                     qPrintable(QStringLiteral("类别 %1 两处都进").arg(kind)));
            QVERIFY2(!(isVoicePlaybackKind(kind) && isFileRowAttachmentKind(kind)),
                     qPrintable(QStringLiteral("类别 %1 两处都进（播放条与行）").arg(kind)));
            QVERIFY2(!(isVoicePlaybackKind(kind) && isThumbnailAttachmentKind(kind)),
                     qPrintable(QStringLiteral("类别 %1 两处都进（播放条与缩略图）").arg(kind)));
        }
    }

    /// 待存项里**只有录音**要问一句再删（需求第 4 条：自产附件的移除会连带删文件）。
    ///
    /// 判据只有这一处（`removePendingAttachment` 调它），而它错了是**静默**的：不问就是当场删掉
    /// 一个用户刚录的文件；反过来对图片/引用型问一句，是在问一件不会发生的事。
    void onlyPendingRecordingsNeedConfirmationBeforeRemoval()
    {
        // 录音：自产（数据目录里的相对路径）且已经落盘 → 问
        QVERIFY(pendingRemovalNeedsConfirmation(
            pendingReference(AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a"))));
        // 引用型（视频 / 其它文件）：只记原路径、不碰磁盘 → 不问
        QVERIFY(!pendingRemovalNeedsConfirmation(
            pendingReference(AttachmentKind::kOther, QStringLiteral("D:/文档/报告.docx"))));
        QVERIFY(!pendingRemovalNeedsConfirmation(
            pendingReference(AttachmentKind::kVideo, QStringLiteral("D:/影片/a.mp4"))));
        // 图片：还没落盘（位图在内存里或只是磁盘来源路径）→ 不问
        QVERIFY(!pendingRemovalNeedsConfirmation(pendingImage(QImage(4, 4, QImage::Format_ARGB32))));
        // 手写数据里那种"相对但爬出数据目录"的待存路径：来源是引用 → 不问
        QVERIFY(!pendingRemovalNeedsConfirmation(
            pendingReference(AttachmentKind::kOther, QStringLiteral("../outside/x.pdf"))));
    }

    /// 编辑卡的身份键（`previewRowKey`）：同一行 + 同一批待存附件 → 键不变（下标移位也一样）；
    /// 加/删/换一项 → 键变。
    ///
    /// **这条判定就是"插一张图当场出现、点 ✕ 当场消失"的判据**（票 03），现在它对**视频**
    /// 也一样（票 05：加一个视频预览当场出现）。它是纯函数（行与手上的附件进去、键出来，
    /// 不读窗口成员），所以在这里直接测得到——不必挂起窗口去拍照。
    void previewRowKeyTracksThePreviewedAttachments()
    {
        TimelineRow stored = row(2, 500, QStringLiteral("正文"), TimelineKind::kRecord);
        stored.attachments = {
            TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/x.pdf")},
        };
        QImage first(4, 4, QImage::Format_ARGB32);
        first.fill(Qt::red);
        QImage second(4, 4, QImage::Format_ARGB32);
        second.fill(Qt::blue);

        const QList<TimelineAttachment> allKept = stored.attachments; // 什么都没删
        const QList<TimelineAttachment> imageOnlyKept = {stored.attachments.at(0)};
        const QList<PendingAttachment> noNew = {};
        const QList<PendingAttachment> withFirst = {pendingImage(first)};
        const QList<PendingAttachment> withVideo = {
            pendingReference(AttachmentKind::kVideo, QStringLiteral("D:/影片/a.mp4"))};

        const QString noNewKey = previewRowKey(stored, allKept, noNew);
        const QString withFirstKey = previewRowKey(stored, allKept, withFirst);
        // 同一批（同一批 token）算两次 → 键相同（令牌在构造时取一次，不会每次随机）
        QCOMPARE(previewRowKey(stored, allKept, withFirst), withFirstKey);

        // 插一张图 → 键变（"预览当场出现"）
        QVERIFY(withFirstKey != noNewKey);
        // **加一个视频 → 键也变**（票 05：视频进了预览，身份判据自己看得出来）
        QVERIFY(previewRowKey(stored, allKept, withVideo) != noNewKey);
        QVERIFY(previewRowKey(stored, allKept, withVideo) != withFirstKey);
        // 再加一项 → 又变
        QVERIFY(previewRowKey(stored, allKept,
                              {pendingImage(first),
                               pendingReference(AttachmentKind::kVideo,
                                                QStringLiteral("D:/影片/a.mp4"))})
                != withFirstKey);
        // 删掉已存的那一张 → 变（"点 ✕ 当场消失"）
        QVERIFY(previewRowKey(stored, imageOnlyKept, withFirst) != withFirstKey);
        // 新图换了一张（张数不变）→ 也得变：令牌若用下标，这里会撞成同一个键、
        // 池子里那张旧卡被复用，预览里显示的就是错的图
        QVERIFY(previewRowKey(stored, allKept, {pendingImage(second)}) != withFirstKey);
        // 两张**内容相同**的图也是两项：token 不同，身份键不同（旧实现用 cacheKey 会撞）
        QCOMPARE(pendingImage(first).token == pendingImage(first).token, false);
        // 换一个视频（同一类别、路径不同）→ 变
        QVERIFY(previewRowKey(stored, allKept,
                              {pendingReference(AttachmentKind::kVideo,
                                                QStringLiteral("D:/影片/b.mp4"))})
                != previewRowKey(stored, allKept, withVideo));

        // 下标移位（前面被删了一条）→ 键不变
        TimelineRow shifted = stored;
        shifted.index = 7;
        QCOMPARE(previewRowKey(shifted, allKept, withFirst), withFirstKey);
        // 内容变 → 键变（既有语义不许退化）
        TimelineRow edited = stored;
        edited.content = QStringLiteral("正文（改过）");
        QVERIFY(previewRowKey(edited, allKept, withFirst) != withFirstKey);
        // 别的类别的附件也在身份里：把那一行身上的它去掉 → 键变
        // （丢了就会与"保存之后那一行"对不上）
        TimelineRow withoutOther = stored;
        withoutOther.attachments = {stored.attachments.at(0)};
        QVERIFY(previewRowKey(withoutOther, allKept, withFirst) != withFirstKey);

        // 预览出来的附件列表里，别的类别**不移位**（图片还在原位，规格第 15 条）：
        // 它与 `saveEdit()` 落盘用的是同一个纯函数，两处顺序因此不可能分家
        const QList<TimelineAttachment> previewed =
            previewAttachments(stored.attachments, allKept, noNew);
        QCOMPARE(previewed.size(), 2);
        QCOMPARE(previewed.at(0), stored.attachments.at(0)); // images/a.png 还在第一位
        QCOMPARE(previewed.at(1), stored.attachments.at(1)); // D:/x.pdf 还在第二位
    }

    void filtersByType()
    {
        TimelineFilter filter;
        filter.type = TimelineKind::kRecord;
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QCOMPARE(visible.size(), 2); // "写文档"(idx 0) 与 "文档补图"(idx 3)
        for (const TimelineRow &item : visible) {
            QCOMPARE(item.type, TimelineKind::kRecord);
        }
    }

    /// 四类都能各自筛出来——旧版只有三类，这一轮多出的"决策"与"系统"必须真的可筛
    /// （"系统"的编号是 0，最容易在"0 被当成全部"那类下标混用里被吃掉）。
    void filtersEachOfTheFourKinds()
    {
        QCOMPARE(visibleTimelineRows(m_rows, TimelineFilter{.type = TimelineKind::kRecord}).size(), 2);
        QCOMPARE(visibleTimelineRows(m_rows, TimelineFilter{.type = TimelineKind::kThought}).size(), 1);
        QCOMPARE(visibleTimelineRows(m_rows, TimelineFilter{.type = TimelineKind::kDecision}).size(), 1);
        QCOMPARE(visibleTimelineRows(m_rows, TimelineFilter{.type = TimelineKind::kSystem}).size(), 2);

        // "系统"(0) 必须与"全部"(-1) 筛出不同结果，否则就是又把 0 当成了全部
        const int allCount = visibleTimelineRows(m_rows, TimelineFilter{.type = kAllKinds}).size();
        const int systemCount = visibleTimelineRows(m_rows, TimelineFilter{.type = TimelineKind::kSystem}).size();
        QCOMPARE(allCount, 6);
        QVERIFY(systemCount != allCount);
    }

    /// 单行判据与"整份筛一遍"必须逐行一致（架构审查候选 03：写完只补一行时用的就是它）。
    /// 两份判据一旦分家，补出来的那一行会与整份 reload 的结果不同——而那是静默的。
    void singleRowFilterPredicateAgreesWithFullFilter()
    {
        TimelineFilter filter;
        filter.type = TimelineKind::kRecord;
        filter.startDate = QDate(2024, 6, 11);
        filter.endDate = QDate(2024, 6, 12);
        filter.search = QStringLiteral("文档");
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QSet<int> expected;
        for (const TimelineRow &row : visible) {
            expected.insert(row.index);
        }
        for (const TimelineRow &row : m_rows) {
            QCOMPARE(timelineRowMatchesFilter(row, filter), expected.contains(row.index));
        }
    }

    /// kAllKinds(-1) 是"全部"，不能被当成"等于 -1 的类型"而筛空。
    void typeMinusOneMeansAll()
    {
        TimelineFilter filter;
        filter.type = kAllKinds;
        QCOMPARE(visibleTimelineRows(m_rows, filter).size(), 6);
    }

    /// 筛选 tab 的档位表：五档、覆盖"全部"与四个分类、没有重复。
    /// 界面上那排按钮就是照着它建的，所以它错了按钮就错。
    void filterKindsCoverAllAndEveryKind()
    {
        QCOMPARE(kFilterKindCount, 5);
        QSet<int> seen;
        for (int i = 0; i < kFilterKindCount; ++i) {
            QVERIFY2(!seen.contains(kFilterKinds[i]), "档位表里有重复的分类");
            seen.insert(kFilterKinds[i]);
        }
        QVERIFY(seen.contains(kAllKinds));
        for (int kind : {TimelineKind::kSystem, TimelineKind::kRecord, TimelineKind::kThought,
                         TimelineKind::kDecision}) {
            QVERIFY2(seen.contains(kind), "档位表漏了一个分类");
        }
    }

    /// **类型下拉里没有"系统"**：系统条目是核心自动写的（计时记录、目标状态镜像），
    /// 不该由用户手工挑。这条钉住的是"用户能创建哪些分类"这个口径——
    /// 两个窗口都拿 `timelineComboLabels()` 填下拉，所以它对了下拉就对了。
    void writableKindsExcludeSystem()
    {
        QCOMPARE(TimelineKind::kWritableCount, 3);
        for (int i = 0; i < TimelineKind::kWritableCount; ++i) {
            QVERIFY2(TimelineKind::kWritable[i] != TimelineKind::kSystem,
                     "系统不该出现在用户可选的分类里");
        }
        QCOMPARE(TimelineKind::kWritable[0], TimelineKind::kRecord);
        QCOMPARE(TimelineKind::kWritable[1], TimelineKind::kThought);
        QCOMPARE(TimelineKind::kWritable[2], TimelineKind::kDecision);

        // 下拉里真的只有这三项，文字与顺序都对
        const QStringList labels = timelineComboLabels();
        QCOMPARE(labels.size(), 3);
        QCOMPARE(labels, QStringList({QStringLiteral("记录"), QStringLiteral("思考"),
                                      QStringLiteral("决策")}));
        QVERIFY2(!labels.contains(QStringLiteral("系统")), "下拉里不该有\"系统\"");
    }

    /// 分类名只有一份（筛选 tab 与类型下拉共用）：每一档都有非空且互不相同的名字，
    /// 且"系统"确实叫系统。两处各写一遍字面量正是会分裂的地方。
    void kindLabelsAreCompleteAndUnique()
    {
        QStringList labels;
        for (int i = 0; i < kFilterKindCount; ++i) {
            const QString label = timelineKindLabel(kFilterKinds[i]);
            QVERIFY2(!label.isEmpty(), "有档位没有名字");
            labels << label;
        }
        QCOMPARE(labels.size(), QSet<QString>(labels.begin(), labels.end()).size());
        QCOMPARE(timelineKindLabel(kAllKinds), QStringLiteral("全部"));
        QCOMPARE(timelineKindLabel(TimelineKind::kSystem), QStringLiteral("系统"));
        QCOMPARE(timelineKindLabel(TimelineKind::kRecord), QStringLiteral("记录"));
        QCOMPARE(timelineKindLabel(TimelineKind::kThought), QStringLiteral("思考"));
        QCOMPARE(timelineKindLabel(TimelineKind::kDecision), QStringLiteral("决策"));
    }

    void searchIsCaseInsensitiveSubstring()
    {
        TimelineFilter filter;
        filter.search = QStringLiteral("文档");
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QCOMPARE(visible.size(), 2); // "写文档"(idx 0) 与 "文档补图"(idx 3)
        QCOMPARE(visible.at(0).index, 3); // 默认倒序 → 6/12 的在前
        QCOMPARE(visible.at(1).index, 0);

        // 大小写不敏感：灌大写也要命中
        TimelineFilter upper;
        upper.search = QStringLiteral("ABC");
        QList<TimelineRow> mixed = {row(0, 100, QStringLiteral("hello abc"), TimelineKind::kRecord)};
        QCOMPARE(visibleTimelineRows(mixed, upper).size(), 1);
    }

    void searchMissYieldsNothing()
    {
        TimelineFilter filter;
        filter.search = QStringLiteral("不存在的词");
        QVERIFY(visibleTimelineRows(m_rows, filter).isEmpty());
    }

    /// **搜索能命中附件文件名**（票 11 / 规格第 21 条）。这是最典型的"该显示却不显示"的静默错误：
    /// 用户挂着 `报告.docx`，搜"报告"却什么都没有——最容易让人以为文件根本没存上。
    ///
    /// 四条一起钉住：附件名命中；大小写不敏感（与内容匹配**同一口径**）；内容命中照旧；
    /// 两种命中落在**同一份结果**里（用户不用先想"这条是按内容搜还是按文件名搜"）。
    void searchMatchesAttachmentFileNames()
    {
        TimelineRow byAttachment = row(0, 1000, QString(), TimelineKind::kRecord);
        byAttachment.attachments = {
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/文档/报告.docx")}};
        TimelineRow byContent = row(1, 1001, QStringLiteral("写报告"), TimelineKind::kRecord);
        TimelineRow unrelated = row(2, 1002, QStringLiteral("散步"), TimelineKind::kRecord);
        const QList<TimelineRow> rows = {byAttachment, byContent, unrelated};

        // 内容一个字都没写，只靠附件名命中
        const QList<TimelineRow> onlyAttachment =
            visibleTimelineRows(rows, TimelineFilter{.search = QStringLiteral("报告")});
        QCOMPARE(onlyAttachment.size(), 2); // 附件名那条 + 内容那条（两种命中在同一份结果里）
        QCOMPARE(onlyAttachment.at(0).index, 1); // 默认倒序：时间晚的在前
        QCOMPARE(onlyAttachment.at(1).index, 0);

        // 内容命中的行为完全不变：搜内容里的词，附件那条不该被无辜牵连
        const QList<TimelineRow> onlyContent =
            visibleTimelineRows(rows, TimelineFilter{.search = QStringLiteral("散步")});
        QCOMPARE(onlyContent.size(), 1);
        QCOMPARE(onlyContent.at(0).index, 2);

        // 大小写不敏感——与内容匹配同一条口径（两边都只 toLower 一次）
        TimelineRow upper = row(0, 1000, QString(), TimelineKind::kRecord);
        upper.attachments = {
            TimelineAttachment{AttachmentKind::kVideo, QStringLiteral("D:/影片/Report.MP4")}};
        QCOMPARE(visibleTimelineRows({upper}, TimelineFilter{.search = QStringLiteral("report")}).size(), 1);
        QCOMPARE(visibleTimelineRows({upper}, TimelineFilter{.search = QStringLiteral("REPORT.MP4")}).size(), 1);

        // 一个字都不命中（附件名与内容都没有那个词）→ 空
        QVERIFY(visibleTimelineRows(rows, TimelineFilter{.search = QStringLiteral("预算")}).isEmpty());
    }

    /// **搜的是名字，不是整条路径**（票 11）：挂着 `D:/工作/报告.docx` 的那条该被"报告"命中，
    /// **不该**被"工作"命中——目录名不是用户挂着的那样东西的名字，拿它去命中会让"搜一个目录名
    /// 捞出一大片"（挂在同一个目录下的每一条都冒出来）。
    ///
    /// 顺带钉住"附件名为空"那一档：空路径、以分隔符结尾的路径都没有名字（`attachmentFileName`
    /// 返回空串），**搜不出任何东西**——空名字若被当成"命中一切"，搜索框里随便打一个字就会满屏结果。
    void searchDoesNotMatchAttachmentPathsOrEmptyNames()
    {
        TimelineRow inFolder = row(0, 1000, QString(), TimelineKind::kRecord);
        inFolder.attachments = {
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/工作/报告.docx")}};
        TimelineRow withoutName = row(1, 1001, QString(), TimelineKind::kRecord);
        withoutName.attachments = {
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/工作/")}};
        TimelineRow emptyPath = row(2, 1002, QString(), TimelineKind::kRecord);
        emptyPath.attachments = {TimelineAttachment{AttachmentKind::kOther, QString()}};
        const QList<TimelineRow> rows = {inFolder, withoutName, emptyPath};

        // 目录名不是名字：一条都不该被"工作"捞出来
        QVERIFY(visibleTimelineRows(rows, TimelineFilter{.search = QStringLiteral("工作")}).isEmpty());
        // 整条路径也不参与匹配（"D:/" 既不是名字、也不是用户要找的东西）
        QVERIFY(visibleTimelineRows(rows, TimelineFilter{.search = QStringLiteral("D:/")}).isEmpty());
        // 名字本身照旧命中（"只搜名字"不等于"搜不到"）
        const QList<TimelineRow> hit =
            visibleTimelineRows(rows, TimelineFilter{.search = QStringLiteral("报告")});
        QCOMPARE(hit.size(), 1);
        QCOMPARE(hit.at(0).index, 0);

        // 名字为空的那两条：挂着一个"没有名字的东西"，搜什么都不会因为它冒出来
        QVERIFY(visibleTimelineRows({withoutName, emptyPath},
                                    TimelineFilter{.search = QStringLiteral("png")})
                    .isEmpty());
    }

    /// 一条记录挂**多个附件**、甚至**同名挂两遍**时，结果里它**只出现一次**（票 11）：
    /// 结果里的单位是"一条记录"，不是"一个命中的附件"——同一条记录出现三遍会让人以为记了三笔。
    void manyOrDuplicateAttachmentNamesYieldTheRowOnce()
    {
        TimelineRow many = row(0, 1000, QString(), TimelineKind::kRecord);
        many.attachments = {
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/a/报告.docx")},
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/b/报告.docx")}, // 同名再挂一份
            TimelineAttachment{AttachmentKind::kVideo, QStringLiteral("D:/c/出差.mp4")},
            TimelineAttachment{AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a")},
        };
        const QList<TimelineRow> visible =
            visibleTimelineRows({many}, TimelineFilter{.search = QStringLiteral("报告")});
        QCOMPARE(visible.size(), 1);
        QCOMPARE(visible.at(0).index, 0);

        // 命中后面那几个附件（视频/语音）同样只出一条
        QCOMPARE(visibleTimelineRows({many}, TimelineFilter{.search = QStringLiteral("出差")}).size(), 1);
        QCOMPARE(visibleTimelineRows({many}, TimelineFilter{.search = QStringLiteral("m4a")}).size(), 1);
        // 没挂上的词仍然一条不出
        QVERIFY(visibleTimelineRows({many}, TimelineFilter{.search = QStringLiteral("合同")}).isEmpty());
    }

    /// **一个附件都没有的条目，结果与今天逐条一致**（票 11 的回归面）：这一票只加了"或附件名命中"
    /// 这一条，没有附件的行必须与改之前完全一样——所以拿 `init()` 那份无附件的固定数据再走一遍
    /// 内容命中的老用例，逐条对上下标。
    void searchWithoutAnyAttachmentsIsUnchanged()
    {
        const QList<TimelineRow> visible =
            visibleTimelineRows(m_rows, TimelineFilter{.search = QStringLiteral("文档")});
        QCOMPARE(visible.size(), 2);
        QCOMPARE(visible.at(0).index, 3); // "文档补图"（6/12）
        QCOMPARE(visible.at(1).index, 0); // "写文档"（6/10）
        for (const TimelineRow &item : visible) {
            QVERIFY(item.attachments.isEmpty()); // 这份数据本来就没有附件
        }

        // 一个附件都没有的行（老形状 / 手写数据）照旧只看内容：搜附件名那种词一条都不出
        TimelineRow noAttachments = row(0, 1000, QStringLiteral("有内容"), TimelineKind::kRecord);
        QVERIFY(visibleTimelineRows({noAttachments}, TimelineFilter{.search = QStringLiteral("png")})
                    .isEmpty());
        QCOMPARE(visibleTimelineRows({noAttachments}, TimelineFilter{.search = QStringLiteral("内容")})
                     .size(),
                 1);
    }

    /// **搜索的折叠口径就是 `toLower()`，不是 `Qt::CaseInsensitive` 的 case folding**（候选 07）。
    ///
    /// 这一条是给"以后顺手换成 `contains(term, Qt::CaseInsensitive)`"的人看的：它在希腊终结
    /// sigma 上会多命中（`ΟΣ` 搜 `ος`），看起来"更对"，但那是产品口径的变化（同样会影响
    /// 附件名匹配），必须由一次显式决定，不能在性能优化里捎带改掉。普通大小写仍照旧命中。
    void searchKeepsTheOldToLowerFolding()
    {
        struct Case
        {
            const char *content;
            const char *term;
        };
        const Case cases[] = {
            {"ΟΣ", "ος"},        // toLower: 不命中；CaseInsensitive: 命中
            {"İstanbul", "istanbul"}, // toLower 产出 i + 组合点：不命中
            {"Straße", "STRASSE"},    // 两边都不做 ß→ss 展开：不命中
            {"abc", "ABC"},           // 普通大小写：命中
            {"写文档", "文档"},         // 中文：命中
        };
        for (const Case &item : cases) {
            const QString content = QString::fromUtf8(item.content);
            const QString term = QString::fromUtf8(item.term);
            const bool expected = content.toLower().contains(term.toLower());
            const QList<TimelineRow> rows = {row(0, 1000, content, TimelineKind::kRecord)};
            QCOMPARE(!visibleTimelineRows(rows, TimelineFilter{.search = term}).isEmpty(), expected);
        }
    }

    /// **按行 lowercase 只造一次**（候选 07 的核心）：第二轮同一份搜索不再有 lowercase 构建，
    /// 命中集合与第一轮逐项一致。没有这条，缓存失效写错会变成"搜第二次结果不一样"的静默错误。
    void searchReusesPerRowLowercase()
    {
        QList<TimelineRow> rows = m_rows;
        rows[1].attachments = {
            TimelineAttachment{AttachmentKind::kOther, QStringLiteral("D:/文档/Report.DOCX")}};
        const TimelineFilter filter{.search = QStringLiteral("REPORT")}; // 只有小写化后才命中

        timeline_search_probe::reset();
        const QList<int> first = visibleTimelineIndexes(rows, filter);
        const timeline_search_probe::Snapshot firstStats = timeline_search_probe::take();

        timeline_search_probe::reset();
        const QList<int> second = visibleTimelineIndexes(rows, filter);
        const timeline_search_probe::Snapshot secondStats = timeline_search_probe::take();

        QCOMPARE(second, first);
        QCOMPARE(second.size(), 1);
        QVERIFY(firstStats.lowerBuilds > 0);   // 第一轮建了正文 + 附件名的小写副本
        QCOMPARE(secondStats.lowerBuilds, 0);  // 第二轮一份都不再建
        QCOMPARE(secondStats.hits, firstStats.hits);
        QCOMPARE(secondStats.hitDigest, firstStats.hitDigest);
    }

    /// 起始日当天整天都算在区间内：边界处的 00:00:00 必须命中。
    void startDateIsInclusive()
    {
        TimelineFilter filter;
        filter.startDate = QDate(2024, 6, 11);
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QCOMPARE(visible.size(), 4); // idx 2 / 3 / 4 / 5
        for (const TimelineRow &item : visible) {
            QVERIFY(item.timestamp >= dayStart(2024, 6, 11));
        }
    }

    /// 结束日当天整天都算在区间内：23:59:59 必须命中，次日 00:00:00 必须落选。
    void endDateIsInclusiveOfWholeDay()
    {
        TimelineFilter filter;
        filter.endDate = QDate(2024, 6, 12);
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QCOMPARE(visible.size(), 5); // idx 0 / 1（6/10）、2（6/11）、3 / 4（6/12）
        for (const TimelineRow &item : visible) {
            QVERIFY(item.timestamp <= dayEnd(2024, 6, 12));
        }

        // 结束日当天的最后一秒要被收进来
        QList<TimelineRow> edge = {row(0, dayEnd(2024, 6, 12), QStringLiteral("当天最后一秒"), TimelineKind::kRecord)};
        QCOMPARE(visibleTimelineRows(edge, filter).size(), 1);
        // 次日第一秒必须落选
        QList<TimelineRow> next = {row(0, dayStart(2024, 6, 13), QStringLiteral("次日第一秒"), TimelineKind::kRecord)};
        QVERIFY(visibleTimelineRows(next, filter).isEmpty());
    }

    void startAndEndCombineAsRange()
    {
        TimelineFilter filter;
        filter.startDate = QDate(2024, 6, 11);
        filter.endDate = QDate(2024, 6, 12);
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QCOMPARE(visible.size(), 3); // idx 2 / 3 / 4
        QCOMPARE(visible.at(0).index, 4); // 倒序：6/12 20:00
        QCOMPARE(visible.at(1).index, 3); // 6/12 16:00
        QCOMPARE(visible.at(2).index, 2); // 6/11 10:00
    }

    /// 无效日期 = 不限（用户清空选择器后就是这个状态）。
    void invalidDatesMeanUnbounded()
    {
        TimelineFilter filter;
        filter.startDate = QDate();
        filter.endDate = QDate();
        QCOMPARE(visibleTimelineRows(m_rows, filter).size(), 6);
    }

    void descendingIsDefaultAndSortsByTimestamp()
    {
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, TimelineFilter());
        for (int i = 1; i < visible.size(); ++i) {
            QVERIFY(visible.at(i - 1).timestamp >= visible.at(i).timestamp);
        }
        QCOMPARE(visible.first().index, 5); // 6/13 最晚
        QCOMPARE(visible.last().index, 0);  // 6/10 最早
    }

    void ascendingSortsTheOtherWay()
    {
        TimelineFilter filter;
        filter.descending = false;
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        for (int i = 1; i < visible.size(); ++i) {
            QVERIFY(visible.at(i - 1).timestamp <= visible.at(i).timestamp);
        }
        QCOMPARE(visible.first().index, 0);
        QCOMPARE(visible.last().index, 5);
    }

    /// stable_sort：同一时间戳的多行保持输入顺序（输入是核心按 DFS 序给的快照，
    /// 顺序若不稳定会表现为"列表顺序看起来随机"）。
    void equalTimestampsKeepInputOrder()
    {
        const qint64 same = dayStart(2024, 6, 10) + 3600;
        const QList<TimelineRow> rows = {
            row(7, same, QStringLiteral("甲"), 0),
            row(8, same, QStringLiteral("乙"), 0),
            row(9, same, QStringLiteral("丙"), 0),
        };
        const QList<TimelineRow> visible = visibleTimelineRows(rows, TimelineFilter());
        QCOMPARE(visible.size(), 3);
        QCOMPARE(visible.at(0).index, 7);
        QCOMPARE(visible.at(1).index, 8);
        QCOMPARE(visible.at(2).index, 9);
    }

    /// 附件类别的编号是**跨版本身份**（ADR-0031）：与 Rust 核心 `AttachmentKind` 一一对应，
    /// 只增不改。两侧各有一条测试钉住它（Rust 侧在 `jiwei-ffi-c` 的附件往返测试里）。
    void attachmentKindsMatchTheCoreNumbering()
    {
        QCOMPARE(AttachmentKind::kImage, 0);
        QCOMPARE(AttachmentKind::kVideo, 1);
        QCOMPARE(AttachmentKind::kVoice, 2);
        QCOMPARE(AttachmentKind::kOther, 3);
        QCOMPARE(kAttachmentFieldSeparator, ',');
    }

    /// FFI 附件编码的往返（C++ 侧这一半）：每项 `类别号,路径`、`'\n'` 连接。
    /// **路径里带分隔符**（逗号）也必须原样回来——解析只按第一个分隔符切。
    void attachmentTextRoundTripsPathsWithSeparator()
    {
        const QList<TimelineAttachment> attachments =
            imageAttachments({QStringLiteral("images/a.png"), QStringLiteral("images/b,c.png")});
        const QString text = encodeTimelineAttachments(attachments);
        QCOMPARE(text, QStringLiteral("0,images/a.png\n0,images/b,c.png"));
        QCOMPARE(timelineAttachmentsFromText(text), attachments);
        QCOMPARE(imagePathsOf(timelineAttachmentsFromText(text)),
                 QStringList({QStringLiteral("images/a.png"), QStringLiteral("images/b,c.png")}));

        // 没有附件 → 空文本（调用方据此传 NULL）
        QVERIFY(encodeTimelineAttachments({}).isEmpty());
        QVERIFY(timelineAttachmentsFromText(QString()).isEmpty());
        QVERIFY(imagePathsOf({}).isEmpty());
    }

    /// 解码的容错口径与核心一致：缺分隔符、类别不是数字、路径为空、**未知类别号**都跳过，
    /// 顺序不变。**别的类别要收下**：界面只用图片，但编辑一条记录时它身上别的附件
    /// 必须原样带回去（核心的 update 是整份替换，丢掉就是静默删数据）。
    void attachmentTextDecodeSkipsGarbageButKeepsOtherKinds()
    {
        const QString text = QStringLiteral("0,images/a.png\n"
                                            "7,unknown.png\n"
                                            "图片,b.png\n"
                                            "0,\n"
                                            "2,recordings/v.m4a\n"
                                            "3,D:/x,y.pdf\n"
                                            "0,images/c.png");
        const QList<TimelineAttachment> attachments = timelineAttachmentsFromText(text);
        QCOMPARE(attachments.size(), 4);
        // 期望值先命名：花括号初始化里有逗号，直接写进 QCOMPARE 会被宏当成两个实参
        const TimelineAttachment first{AttachmentKind::kImage, QStringLiteral("images/a.png")};
        const TimelineAttachment voice{AttachmentKind::kVoice, QStringLiteral("recordings/v.m4a")};
        const TimelineAttachment other{AttachmentKind::kOther, QStringLiteral("D:/x,y.pdf")};
        const TimelineAttachment last{AttachmentKind::kImage, QStringLiteral("images/c.png")};
        QCOMPARE(attachments.at(0), first);
        QCOMPARE(attachments.at(1), voice);
        QCOMPARE(attachments.at(2), other);
        QCOMPARE(attachments.at(3), last);
        // 编码回去时**别的类别一项不少**（这就是"编辑不丢附件"的判据）；
        // 被跳过的坏项当然不会回来
        QCOMPARE(encodeTimelineAttachments(attachments),
                 QStringLiteral("0,images/a.png\n2,recordings/v.m4a\n3,D:/x,y.pdf\n0,images/c.png"));
        // 只要图片时只拿图片
        QCOMPARE(imagePathsOf(attachments),
                 QStringList({QStringLiteral("images/a.png"), QStringLiteral("images/c.png")}));
    }

    /// **附件的来源**过 FFI 接缝：界面拿到的答案就是核心那一条判据的答案
    /// （不是 C++ 又写了一份）。它决定"移除这个附件要不要确认"与"能不能删文件"。
    ///
    /// 三条路径：自产（数据目录内的相对路径）、引用（绝对路径）、**判不准**（相对但会爬出
    /// 数据目录 / 空路径）——判不准的倒向"不删"那一侧（ADR-0032）。
    void attachmentSourceCrossesTheFfiSeam()
    {
        // 自产：图片与录音都落在数据目录里，记的是相对路径（反斜杠也算）
        QCOMPARE(attachmentSourceOf(QStringLiteral("images/a.png")), AttachmentSource::SelfProduced);
        QCOMPARE(attachmentSourceOf(QStringLiteral("images\\a.png")), AttachmentSource::SelfProduced);
        QCOMPARE(attachmentSourceOf(QStringLiteral("recordings/v.m4a")),
                 AttachmentSource::SelfProduced);

        // 引用：绝对路径——**应用永远不删这个文件**
        QCOMPARE(attachmentSourceOf(QStringLiteral("D:/影片/movie.mp4")),
                 AttachmentSource::Referenced);
        QCOMPARE(attachmentSourceOf(QStringLiteral("C:\\图片\\a.png")), AttachmentSource::Referenced);
        QCOMPARE(attachmentSourceOf(QStringLiteral("\\\\server\\share\\a.png")),
                 AttachmentSource::Referenced);

        // 判不准：按引用处理
        QCOMPARE(attachmentSourceOf(QStringLiteral("../outside/a.png")),
                 AttachmentSource::Referenced);
        QCOMPARE(attachmentSourceOf(QString()), AttachmentSource::Referenced);
    }

    /// **路径形状**也过 FFI 接缝（票 08 新加的那一条判据），而且它与**来源**不是同一个问题：
    ///   - 形状答"文件在哪"——绝对原样用、其余相对**数据目录**解析；
    ///   - 来源答"应用能不能删"——`../outside/a.png` 的形状是相对的，来源却是引用（永不删）。
    /// 混起来的两条边界都静默：爬出数据目录的相对路径会被当绝对路径用（找不到文件），
    /// 绝对路径会被拼成 `数据目录/D:/x.png`（同样找不到）。
    void attachmentPathShapeCrossesTheFfiSeam()
    {
        QVERIFY(attachmentPathIsAbsolute(QStringLiteral("D:/图片/a.png")));
        QVERIFY(attachmentPathIsAbsolute(QStringLiteral("C:\\图片\\a.png")));
        QVERIFY(attachmentPathIsAbsolute(QStringLiteral("\\\\server\\share\\a.png")));
        QVERIFY(attachmentPathIsAbsolute(QStringLiteral("\\rooted.png")));
        QVERIFY(!attachmentPathIsAbsolute(QStringLiteral("images/a.png")));
        QVERIFY(!attachmentPathIsAbsolute(QStringLiteral("recordings/v.m4a")));
        QVERIFY(!attachmentPathIsAbsolute(QStringLiteral("../outside/a.png"))); // 形状相对、来源引用
        QVERIFY(!attachmentPathIsAbsolute(QString()));

        // 两个判据各答各的（同一条路径上给出不同的答案，这正是它们必须分开的理由）
        QCOMPARE(attachmentSourceOf(QStringLiteral("../outside/a.png")),
                 AttachmentSource::Referenced);
        QVERIFY(!attachmentPathIsAbsolute(QStringLiteral("../outside/a.png")));
    }

    /// 缩略图排只收**图片与视频**（票 06/10 的两类各有别的形态：其它文件成一行、语音是内联
    /// 播放条）。这条判据有两个用户（按类别挑缩略图、以及票 08 在它之上再筛掉丢了的那些），
    /// 所以单独钉住。
    void onlyImagesAndVideosAreThumbnails()
    {
        QVERIFY(isThumbnailAttachmentKind(AttachmentKind::kImage));
        QVERIFY(isThumbnailAttachmentKind(AttachmentKind::kVideo));
        QVERIFY(!isThumbnailAttachmentKind(AttachmentKind::kVoice));
        QVERIFY(!isThumbnailAttachmentKind(AttachmentKind::kOther));
    }

    /// 移除一个**已存**附件：自产且**文件还在**的会连带删文件，所以先问；引用型（视频这类）
    /// 只是摘引用，所以**不问**（`confirm` 一次都不该被调到）。用户取消 = **两样都不动**
    /// （返回的列表原样，这一项留着）。
    ///
    /// 票 08 多一个事实：**自产但已经丢了的**附件也没有文件可删，所以同样**不问**——
    /// 问一句"移除后文件会一起删掉"是假话，而"丢失的附件移除时不碰磁盘"正是那一票的验收。
    void removingAStoredAttachmentAsksOnlyForSelfProduced()
    {
        int asked = 0;
        const auto confirmYes = [&asked]() {
            ++asked;
            return true;
        };
        const auto confirmNo = [&asked]() {
            ++asked;
            return false;
        };
        const TimelineAttachment imageA{AttachmentKind::kImage, QStringLiteral("images/a.png")};
        const TimelineAttachment imageB{AttachmentKind::kImage, QStringLiteral("images/b.png")};
        const QList<TimelineAttachment> kept{imageA, imageB};

        // 自产 + 文件还在：问了；确认 → 这一项从列表里去掉
        QCOMPARE(keptAttachmentsAfterRemoval(kept, imageA, /*fileExists=*/true, confirmYes),
                 QList<TimelineAttachment>({imageB}));
        QCOMPARE(asked, 1);
        // 自产 + 取消 → 一项都不动（磁盘上的文件也留着：落盘时才按核心交回的清单删）
        QCOMPARE(keptAttachmentsAfterRemoval(kept, imageA, true, confirmNo), kept);
        QCOMPARE(asked, 2);

        // 自产但**已经丢了**（文件不在）：没有文件可删，所以**不问**，直接摘掉
        QCOMPARE(keptAttachmentsAfterRemoval(kept, imageA, /*fileExists=*/false, confirmNo),
                 QList<TimelineAttachment>({imageB}));
        QCOMPARE(asked, 2); // confirm 一次都没被调到

        // 引用型（含判不准的）：**不问**（confirm 一次都不该被调到），直接摘引用。
        // 视频是引用型：摘掉它不动磁盘上那个文件（用户的原片），所以没有确认框。
        const TimelineAttachment video{AttachmentKind::kVideo, QStringLiteral("D:/影片/movie.mp4")};
        QCOMPARE(keptAttachmentsAfterRemoval(kept, video, true, confirmNo), kept);
        QCOMPARE(keptAttachmentsAfterRemoval(
                     QList<TimelineAttachment>({video, imageB}), video, true, confirmNo),
                 QList<TimelineAttachment>({imageB}));
        QCOMPARE(keptAttachmentsAfterRemoval(
                     kept, TimelineAttachment{AttachmentKind::kImage,
                                              QStringLiteral("../outside/a.png")},
                     true, confirmNo),
                 kept);
        // 引用型 + 文件不在：同样不问（引用型本来就不删磁盘上的东西）
        QCOMPARE(keptAttachmentsAfterRemoval(
                     QList<TimelineAttachment>({video, imageB}), video, false, confirmNo),
                 QList<TimelineAttachment>({imageB}));
        QCOMPARE(asked, 2);

        // 同一个位置挂着两项时只摘掉一项（`removeAll` 会把两项一起抹掉 = "删一张丢两张"）
        const QList<TimelineAttachment> duplicated{imageA, imageA};
        QCOMPARE(keptAttachmentsAfterRemoval(duplicated, imageA, true, confirmYes).size(), 1);
        // 丢了的那些也照"一项抵一项"的规矩摘
        QCOMPARE(keptAttachmentsAfterRemoval(duplicated, imageA, false, confirmNo).size(), 1);
    }

    /// **计划阶段只按类别**：图片 / 视频先按缩略图占位（`Deferred`），语音 / 其它文件成行；
    /// 不量文件、不读头（窗口外不读盘的边界）。
    void attachmentRowsDeferredSplitsByKindOnly()
    {
        const QList<TimelineAttachment> attachments{
            attachment(AttachmentKind::kImage, QStringLiteral("images/a.png")),
            attachment(AttachmentKind::kVideo, QStringLiteral("D:/影片/a.mp4")),
            attachment(AttachmentKind::kVoice, QStringLiteral("recordings/a.m4a")),
            attachment(AttachmentKind::kOther, QStringLiteral("D:/文档/a.pdf")),
        };
        const attachment_rows::Plan plan = attachment_rows::deferred(attachments);
        QCOMPARE(plan.total, 4);
        QCOMPARE(plan.thumbnailCount(), 2);
        QCOMPARE(plan.rowCount(), 2);
        QCOMPARE(plan.rows, QList<int>({2, 3}));
        QCOMPARE(plan.thumbnails.at(0).attachmentIndex, 0);
        QVERIFY(plan.thumbnails.at(0).state == attachment_geometry::State::Deferred);
        QCOMPARE(plan.thumbnails.at(1).attachmentIndex, 1);
        QVERIFY(plan.thumbnails.at(1).state == attachment_geometry::State::Deferred);
    }

    /// **正常图片 / 视频进缩略图排**：解析后带上真实本体尺寸，行区只剩语音 / 其它文件。
    void attachmentRowsResolvedKeepsReadableThumbnails()
    {
        const QList<TimelineAttachment> attachments{
            attachment(AttachmentKind::kImage, QStringLiteral("images/a.png")),
            attachment(AttachmentKind::kVideo, QStringLiteral("D:/影片/a.mp4")),
            attachment(AttachmentKind::kVoice, QStringLiteral("recordings/a.m4a")),
            attachment(AttachmentKind::kOther, QStringLiteral("D:/文档/a.pdf")),
        };
        const attachment_rows::Plan plan = attachment_rows::resolved(
            attachments, [](int index, const TimelineAttachment &) {
                return index == 0 ? readableBody(QSize(160, 120))
                                  : readableBody(QSize(180, 101));
            });
        QCOMPARE(plan.total, 4);
        QCOMPARE(plan.thumbnailCount(), 2);
        QCOMPARE(plan.rowCount(), 2);
        QCOMPARE(plan.rows, QList<int>({2, 3}));
        QVERIFY(plan.thumbnails.at(0).state == attachment_geometry::State::Known);
        QCOMPARE(plan.thumbnails.at(0).body, QSize(160, 120));
        QVERIFY(plan.thumbnails.at(1).state == attachment_geometry::State::Known);
        QCOMPARE(plan.thumbnails.at(1).body, QSize(180, 101));
        QCOMPARE(plan.unreadable, 0);
    }

    /// **丢失文件、损坏图片成行；坏视频仍留在缩略图排**：坏视频有固定 16:9 兜底盒与
    /// 播放路径（ADR-0033 / 0047 / 0059），不降级成文件行。`unreadable` 仍数"文件在但读不出"。
    void attachmentRowsResolvedPutsMissingAndBadImagesInRowsButKeepsBadVideoInStrip()
    {
        const QList<TimelineAttachment> attachments{
            attachment(AttachmentKind::kImage, QStringLiteral("images/gone.png")),
            attachment(AttachmentKind::kImage, QStringLiteral("images/broken.png")),
            attachment(AttachmentKind::kVideo, QStringLiteral("D:/影片/broken.mp4")),
            attachment(AttachmentKind::kVideo, QStringLiteral("D:/影片/ok.mp4")),
        };
        const attachment_rows::Plan plan = attachment_rows::resolved(
            attachments, [](int index, const TimelineAttachment &) {
                switch (index) {
                case 0: return missingFile();
                case 1: return unreadablePresent();
                case 2: return unreadablePresent();
                default: return readableBody(QSize(180, 101));
                }
            });
        QCOMPARE(plan.total, 4);
        QCOMPARE(plan.rows, QList<int>({0, 1}));
        QCOMPARE(plan.thumbnailCount(), 2);
        // 坏视频：仍在缩略图排，状态 = Unavailable（估高走 16:9 兜底）。
        QCOMPARE(plan.thumbnails.at(0).attachmentIndex, 2);
        QCOMPARE(plan.thumbnails.at(0).kind, AttachmentKind::kVideo);
        QVERIFY(plan.thumbnails.at(0).state == attachment_geometry::State::Unavailable);
        QCOMPARE(attachment_geometry::estimatedBody(plan.thumbnails.at(0), QSize(180, 120)),
                 QSize(180, 101));
        // 正常视频：仍在缩略图排，真实几何。
        QCOMPARE(plan.thumbnails.at(1).attachmentIndex, 3);
        QVERIFY(plan.thumbnails.at(1).state == attachment_geometry::State::Known);
        QCOMPARE(plan.unreadable, 2);
        // 每一项只在一处出现。
        QCOMPARE(plan.thumbnailCount() + plan.rowCount(), plan.total);
    }

    /// **坏视频的估高仍是 16:9 兜底**：不是文件行的 44px；卡片组装也按缩略图排（可播放）。
    void attachmentRowsBadVideoKeepsTheFallbackShape()
    {
        const QList<TimelineAttachment> attachments{
            attachment(AttachmentKind::kVideo, QStringLiteral("D:/影片/broken.mp4")),
        };
        const attachment_rows::Plan plan = attachment_rows::resolved(
            attachments, [](int, const TimelineAttachment &) { return unreadablePresent(); });

        QVERIFY(plan.rows.isEmpty());
        QCOMPARE(plan.rowCount(), 0);
        QCOMPARE(plan.thumbnailCount(), 1);
        QCOMPARE(plan.unreadable, 1);
        QVERIFY(plan.thumbnails.at(0).state == attachment_geometry::State::Unavailable);
        QCOMPARE(attachment_geometry::estimatedBody(plan.thumbnails.at(0), QSize(180, 120)),
                 QSize(180, 101));
        // 估高 = 16:9 兜底盒（101 + 8 项边距），不是一条 44px 附件行。
        QCOMPARE(estimatedHeightOf(plan, 408),
                 2 * row_height::CardMetrics().cardInset
                     + row_height::CardMetrics().timestampHeight
                     + row_height::CardMetrics().gap + 101 + 8);
        QVERIFY(estimatedHeightOf(plan, 408) > 44);
    }

    /// **不可读图片不再产生幽灵估高**：解析前按缩略图占位（195px），解析后是**一条 44px 行**
    /// （卡片上真的画得出来），而不是"缩略图占位 + 行"两份高度。
    void attachmentRowsUnreadableImageHasOneVisibleRowAndNoGhostHeight()
    {
        const QList<TimelineAttachment> attachments{
            attachment(AttachmentKind::kImage, QStringLiteral("images/broken.png")),
        };
        const int before = estimatedHeightOf(attachment_rows::deferred(attachments), 408);
        const attachment_rows::Plan plan = attachment_rows::resolved(
            attachments, [](int, const TimelineAttachment &) { return unreadablePresent(); });
        const int after = estimatedHeightOf(plan, 408);

        QVERIFY(plan.thumbnails.isEmpty());
        QCOMPARE(plan.rowCount(), 1);
        QCOMPARE(plan.unreadable, 1);
        // 解析前：一张 180x120 占位缩略图（120 + 8 项边距）。
        QCOMPARE(before, 2 * row_height::CardMetrics().cardInset
                            + row_height::CardMetrics().timestampHeight
                            + row_height::CardMetrics().gap + 120 + 8);
        // 解析后：一条附件行（44px），没有缩略图、也没有"幽灵"的第二份。
        QCOMPARE(after, 2 * row_height::CardMetrics().cardInset
                            + row_height::CardMetrics().timestampHeight
                            + row_height::CardMetrics().gap
                            + row_height::CardMetrics().attachmentRowHeight);
        QVERIFY(after < before);
    }

    /// **其它类别原样保留**：一条记录里坏了一张图，语音与其它文件仍各在自己的位置；
    /// 三项一项不少、顺序不变（编辑一条记录不该丢别的附件）。
    void attachmentRowsKeepEveryOtherAttachment()
    {
        const QList<TimelineAttachment> attachments{
            attachment(AttachmentKind::kImage, QStringLiteral("images/ok.png")),
            attachment(AttachmentKind::kVoice, QStringLiteral("recordings/a.m4a")),
            attachment(AttachmentKind::kImage, QStringLiteral("images/broken.png")),
            attachment(AttachmentKind::kOther, QStringLiteral("D:/文档/a.pdf")),
        };
        const attachment_rows::Plan plan = attachment_rows::resolved(
            attachments, [](int index, const TimelineAttachment &) {
                return index == 2 ? unreadablePresent() : readableBody(QSize(160, 120));
            });
        QCOMPARE(plan.total, 4);
        QCOMPARE(plan.thumbnailCount(), 1);
        QCOMPARE(plan.thumbnails.at(0).attachmentIndex, 0);
        QCOMPARE(plan.rows, QList<int>({1, 2, 3}));
        // 行里的类别与原始附件逐项对得上（没有把语音 / 其它文件吞掉）。
        QCOMPARE(attachments.at(plan.rows.at(0)).kind, AttachmentKind::kVoice);
        QCOMPARE(attachments.at(plan.rows.at(1)).kind, AttachmentKind::kImage);
        QCOMPARE(attachments.at(plan.rows.at(2)).kind, AttachmentKind::kOther);
    }

    void emptyInputYieldsEmpty()
    {
        QVERIFY(visibleTimelineRows({}, TimelineFilter()).isEmpty());
    }

    /// 四个条件同时生效时应取交集。
    void allConditionsCombine()
    {
        TimelineFilter filter;
        filter.type = TimelineKind::kRecord;
        filter.search = QStringLiteral("文档");
        filter.startDate = QDate(2024, 6, 11);
        filter.endDate = QDate(2024, 6, 12);
        const QList<TimelineRow> visible = visibleTimelineRows(m_rows, filter);
        QCOMPARE(visible.size(), 1);
        QCOMPARE(visible.at(0).index, 3); // "文档补图"，6/12，分类=记录
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::TimelineRowsTest)

#include "TimelineRowsTest.moc"
