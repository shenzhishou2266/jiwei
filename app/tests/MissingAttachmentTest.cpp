// 丢失附件的呈现口径（票 08 / `windows/MissingAttachment.h`）的测试。
//
// 这一票判错的两类后果都是**静默**的，所以每一条都要钉住：
//   - "文件不在了"没被标出来（用户以为自己的数据没了）——判定错，界面上什么都不发生；
//   - 丢了的附件被当成"数据里没有"（取数那一步把它摘掉）——那是**真的丢数据**。
//
// 测试分两层：
//   1. **纯口径**：丢失集合、右键动作表、重新定位、丢失指纹、"哪些该删"（"哪一项去哪一组"
//      是**附件区**的口径，测在 `AttachmentAreaTest`）；
//   2. **取数这一层**：写一份 goals.json（附件指向的文件都不存在）→ 目标句柄 → 时间线句柄 →
//      编码文本 → 附件列表：**一项都不许少**（走真实路径，不是"看代码觉得对"）。
//
// 路径解析（"文件在哪"）也在这里测：绝对形状原样用、相对形状拼数据目录——它与"来源"
// （能不能删）**不是同一个问题**，混起来的两条边界都是静默的（见 `attachmentFullPath` 的注释）。
#include "windows/AttachmentArea.h"
#include "windows/MissingAttachment.h"
#include "windows/AttachmentStore.h"

#include "core/Guard.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>

using namespace jiwei;
using namespace jiwei::attachment_area;
using namespace jiwei::missing_attachment;
using namespace jiwei::attachment_store; // attachmentFullPath：附件的真实位置怎么拼

namespace
{
/// 一批附件里"文件还在"的那些路径（测试里的事实由测试自己给，本模块不碰磁盘）。
missing_attachment::FileExists existingPaths(const QStringList &paths)
{
    return [paths](const TimelineAttachment &attachment) {
        return paths.contains(attachment.path);
    };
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
} // namespace

class MissingAttachmentTest : public QObject
{
    Q_OBJECT

private slots:
    /// 卡片上那句话**只有一份字面量**：附件行、视频播放窗、打开失败的提示框、端到端脚本
    /// 都读它。改了它就该是一次有意的改动（脚本会红）。
    void theLabelIsTheOneSentenceUsersSee()
    {
        QCOMPARE(missingText(), QStringLiteral("文件找不到了"));
    }

    /// "丢了哪些"：按输入顺序、只挑文件不在的那些；一个都没丢时是空列表。
    void missingSetKeepsOrderAndOnlyGoneFiles()
    {
        const QList<TimelineAttachment> attachments{
            image(QStringLiteral("images/a.png")),        // 在
            video(QStringLiteral("D:/影片/b.mp4")),        // 丢
            other(QStringLiteral("D:/文档/c.pdf")),        // 在
            voice(QStringLiteral("recordings/d.m4a")),    // 丢
        };
        const QList<TimelineAttachment> missing =
            missingAttachments(attachments, existingPaths({QStringLiteral("images/a.png"),
                                                           QStringLiteral("D:/文档/c.pdf")}));
        QCOMPARE(missing.size(), 2);
        QCOMPARE(missing.at(0), video(QStringLiteral("D:/影片/b.mp4")));
        QCOMPARE(missing.at(1), voice(QStringLiteral("recordings/d.m4a")));

        const QList<TimelineAttachment> none =
            missingAttachments({image(QStringLiteral("images/a.png"))},
                               existingPaths({QStringLiteral("images/a.png")}));
        QVERIFY(none.isEmpty());
        QVERIFY(missingAttachments({}, existingPaths({})).isEmpty());
    }

    /// 丢失**指纹**（呈现形态的一部分，不是数据身份）：文件丢/回来都会让它变，所以窗口看得出
    /// "文件刚被删掉 / 刚被重新定位好"并把那一行的控件换掉重建。
    void missingShapeChangesWhenFilesComeAndGo()
    {
        const QList<TimelineAttachment> attachments{image(QStringLiteral("images/a.png")),
                                                   video(QStringLiteral("D:/影片/b.mp4"))};
        const QString allThere =
            missingShape(attachments, existingPaths({QStringLiteral("images/a.png"),
                                                     QStringLiteral("D:/影片/b.mp4")}));
        const QString oneGone =
            missingShape(attachments, existingPaths({QStringLiteral("D:/影片/b.mp4")}));
        const QString bothGone = missingShape(attachments, existingPaths({}));

        QVERIFY(allThere.isEmpty()); // 一个都没丢 → 指纹为空（"这一行没有丢失项"）
        QVERIFY(!oneGone.isEmpty());
        QVERIFY(oneGone != allThere);  // 文件刚被删掉
        QVERIFY(bothGone != oneGone);  // 又丢一个
        QCOMPARE(missingShape(attachments, existingPaths({QStringLiteral("D:/影片/b.mp4")})), oneGone);
        // 重新定位好之后回到"一个都没丢"
        QCOMPARE(missingShape({video(QStringLiteral("D:/影片/b.mp4"))},
                              existingPaths({QStringLiteral("D:/影片/b.mp4")})),
                 QString());
    }

    /// 右键动作表：**"能不能重新定位"是唯一的判据**——给的时候才多一项，它排在分隔线之前
    /// （修复动作），"从条目移除"仍在最后（破坏性动作）。
    ///
    /// 参数是**调用方算好的**"这一处接不接得住重新定位"（行控件：文件丢了 _而且_ 装了回调）：
    /// 只按"文件在不在"给，就会出现一个点了什么都不发生的菜单项。
    void actionTableAddsRelocateOnlyWhenSomebodyCanHandleIt()
    {
        QCOMPARE(attachmentActions(false),
                 QVector<AttachmentAction>({AttachmentAction::Open,
                                            AttachmentAction::RevealInFolder,
                                            AttachmentAction::CopyPath,
                                            AttachmentAction::Remove}));
        QCOMPARE(attachmentActions(true),
                 QVector<AttachmentAction>({AttachmentAction::Open,
                                            AttachmentAction::RevealInFolder,
                                            AttachmentAction::CopyPath,
                                            AttachmentAction::Relocate,
                                            AttachmentAction::Remove}));
    }

    /// 每个动作都有文字与**稳定名字**（探针与脚本按后者断言），两两不同，且首项是"打开"
    /// （需求第 4 条）。**一张表**（`actionSpecs()`）：加一个动作只加一行，不会出现"菜单上有、
    /// 报告里没有"——所以这里同时钉住"表恰好覆盖每一个动作值"。
    void everyActionHasALabelAndAStableName()
    {
        const QVector<AttachmentAction> all{AttachmentAction::Open,
                                            AttachmentAction::RevealInFolder,
                                            AttachmentAction::CopyPath,
                                            AttachmentAction::Relocate,
                                            AttachmentAction::Remove};
        QCOMPARE(actionSpecs().size(), all.size());
        QStringList labels;
        QStringList names;
        for (AttachmentAction action : all) {
            // 表里查得到，而且 `actionLabel` / `actionName` 查的就是表里那一行
            const auto spec = std::find_if(actionSpecs().begin(), actionSpecs().end(),
                                           [action](const ActionSpec &row) {
                                               return row.action == action;
                                           });
            QVERIFY2(spec != actionSpecs().end(), "表里少了这个动作");
            const QString label = actionLabel(action);
            const QString name = QString::fromLatin1(actionName(action));
            QCOMPARE(label, QString::fromUtf8(spec->label));
            QCOMPARE(name, QString::fromLatin1(spec->name));
            QVERIFY2(!label.isEmpty(), qPrintable(name));
            QVERIFY2(!name.isEmpty(), qPrintable(label));
            labels << label;
            names << name;
        }
        QCOMPARE(labels, QStringList({QStringLiteral("打开"), QStringLiteral("打开所在目录"),
                                      QStringLiteral("复制路径"), QStringLiteral("重新定位"),
                                      QStringLiteral("从条目移除")}));
        QCOMPARE(names, QStringList({QStringLiteral("open"), QStringLiteral("revealInFolder"),
                                     QStringLiteral("copyPath"), QStringLiteral("relocate"),
                                     QStringLiteral("remove")}));
        // 两两不同（重复的文案/名字会让"探针说 A、屏幕上是 B"变成可能）
        for (int i = 0; i < labels.size(); ++i) {
            for (int j = i + 1; j < labels.size(); ++j) {
                QVERIFY2(labels.at(i) != labels.at(j), qPrintable(labels.at(i)));
                QVERIFY2(names.at(i) != names.at(j), qPrintable(names.at(i)));
            }
        }
        QCOMPARE(actionLabel(attachmentActions(false).first()), QStringLiteral("打开"));
    }

    /// 重新定位：**只换一项**的路径，位置、顺序与类别都不动（"同一个文件搬到别处了"，不是
    /// "换一个附件"）；没挑到文件 / 这一项已经不在了 → 一项都不动。
    void relocationReplacesOnePathAndKeepsEverythingElse()
    {
        const QList<TimelineAttachment> attachments{
            image(QStringLiteral("images/a.png")),
            video(QStringLiteral("D:/影片/gone.mp4")),
            other(QStringLiteral("D:/文档/c.pdf")),
        };
        const QList<TimelineAttachment> updated = attachmentsAfterRelocation(
            attachments, video(QStringLiteral("D:/影片/gone.mp4")), QStringLiteral("E:/新位置/gone.mp4"));
        QCOMPARE(updated.size(), 3);
        QCOMPARE(updated.at(0), attachments.at(0));
        QCOMPARE(updated.at(2), attachments.at(2));
        QCOMPARE(updated.at(1), video(QStringLiteral("E:/新位置/gone.mp4"))); // 类别不变
        QCOMPARE(updated.at(1).kind, AttachmentKind::kVideo);

        // 同一个位置挂着两项：只换**第一项**（与"只摘一项"同一条规矩）
        const QList<TimelineAttachment> duplicated{image(QStringLiteral("images/a.png")),
                                                   image(QStringLiteral("images/a.png"))};
        const QList<TimelineAttachment> half =
            attachmentsAfterRelocation(duplicated, image(QStringLiteral("images/a.png")),
                                       QStringLiteral("D:/别处/a.png"));
        QCOMPARE(half.at(0), image(QStringLiteral("D:/别处/a.png")));
        QCOMPARE(half.at(1), image(QStringLiteral("images/a.png")));

        // 没挑到文件（对话框取消）/ 这一项已经不在了 → 原样返回
        QCOMPARE(attachmentsAfterRelocation(attachments, attachments.at(1), QString()), attachments);
        QCOMPARE(attachmentsAfterRelocation(attachments, video(QStringLiteral("D:/没有这一项.mp4")),
                                            QStringLiteral("E:/x.mp4")),
                 attachments);
    }

    /// **附件的真实位置按"形状"解析**（不是按"来源"）：绝对原样用、其余相对**数据目录**解析。
    /// 混成一个的话，`../outside/a.png` 会去找"进程工作目录下的 ../outside/a.png"（文件明明在，
    /// 却找不到），而绝对路径的图片会被拼成 `数据目录/D:/x.png`（同样找不到）。
    ///
    /// 形状本身的判定过 FFI 接缝，钉在 `TimelineRowsTest::attachmentPathShapeCrossesTheFfiSeam`
    /// （那条判据属于 `TimelineRows`，测试也跟着它走）。
    void attachmentResolutionIsAboutWhereTheFileIsNotWhetherItCanBeDeleted()
    {
        const QString dataPath = QStringLiteral("D:/数据");
        QCOMPARE(attachmentFullPath(dataPath, QStringLiteral("D:/图片/a.png")),
                 QStringLiteral("D:/图片/a.png")); // 绝对：原样
        QCOMPARE(attachmentFullPath(dataPath, QStringLiteral("images/a.png")),
                 QStringLiteral("D:/数据/images/a.png")); // 相对：拼数据目录
        QCOMPARE(attachmentFullPath(dataPath, QStringLiteral("../outside/a.png")),
                 QStringLiteral("D:/数据/../outside/a.png")); // 相对但爬出去：仍相对数据目录解析
        // 来源那一条没变：爬出数据目录的是引用型（**永远不删**）
        QCOMPARE(attachmentSourceOf(QStringLiteral("../outside/a.png")),
                 AttachmentSource::Referenced);
        QCOMPARE(attachmentSourceOf(QStringLiteral("images/a.png")), AttachmentSource::SelfProduced);
    }

    /// 核心交回的"要清哪些文件"里**真正该删的**：文件不在的那些一个都不删（票 08 的验收
    /// "移除一个已经丢了的附件不碰磁盘上的任何文件"）。
    ///
    /// 这条判据在纯口径里（不是散在窗口里的一行 `if`）：它错了是**静默的**——删的是旧数据目录
    /// 里那个真身，而用户以为自己只是"移除一个已经找不到的附件"。
    void onlyExistingFilesAreDeletable()
    {
        const QList<TimelineAttachment> cleanable{image(QStringLiteral("images/gone.png")),
                                                 image(QStringLiteral("images/ok.png")),
                                                 voice(QStringLiteral("recordings/gone.m4a"))};
        // 只有 `images/ok.png` 在磁盘上：交回的那三项里只有它能删
        QCOMPARE(deletableAttachments(cleanable, existingPaths({QStringLiteral("images/ok.png")})),
                 QList<TimelineAttachment>({image(QStringLiteral("images/ok.png"))}));
        // 一个都不在（换了数据目录之后就是这样）→ **什么都不删**
        QVERIFY(deletableAttachments(cleanable, existingPaths({})).isEmpty());
        QVERIFY(deletableAttachments({}, existingPaths({})).isEmpty());
        // 都在 → 一项不少（别把"该删的"也拦下来）
        QCOMPARE(deletableAttachments(cleanable,
                                      existingPaths({QStringLiteral("images/gone.png"),
                                                     QStringLiteral("images/ok.png"),
                                                     QStringLiteral("recordings/gone.m4a")}))
                     .size(),
                 3);
    }

    /// **取数这一层不会把丢了的附件摘掉**：文件在不在是呈现的事，不是数据的事。
    ///
    /// 走真实路径：写一份 goals.json（三项附件的文件一个都不存在）→ 目标句柄 → 时间线句柄 →
    /// 每行一次的编码文本 → 附件列表。一项都不能少，路径也要逐字不变——少了就是**真的丢数据**，
    /// 而那不会报错。
    void loadingKeepsAttachmentsWhoseFilesAreGone()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goalsPath = dir.filePath(QStringLiteral("goals.json"));
        // 这一份 JSON 用**转义字符串**写，不用 raw string：实测 moc 的预处理器在这段内容上会
        // **静默地"找不到类"**（`No relevant classes found` → 生成的 .moc 是空的 → 链接期才炸成
        // "metaObject 无法解析"），而同样的 raw string 换一段内容就没事。测试文件里的 JSON
        // 一律走转义写法，别再踩这个坑。
        const QByteArray json =
            "[\n"
            "  {\"Id\": \"g1\", \"Title\": \"目标\", \"Description\": \"\",\n"
            "   \"ProcessAnalysis\": \"\", \"ResultFeedback\": \"\", \"Status\": 0, \"Type\": 0,\n"
            "   \"TotalElapsedSeconds\": 0, \"RecurringCompletionCount\": 0, \"Children\": [],\n"
            "   \"Timeline\": [\n"
            "     {\"Timestamp\": \"2026-05-28T09:00:00.0000000+08:00\", \"Content\": \"三个都丢了\",\n"
            "      \"Type\": 1, \"Attachments\": [\n"
            "        {\"Kind\": 0, \"Path\": \"images/gone.png\"},\n"
            "        {\"Kind\": 1, \"Path\": \"D:/影片/没了.mp4\"},\n"
            "        {\"Kind\": 3, \"Path\": \"D:/文档/没了.pdf\"}\n"
            "      ]}\n"
            "   ]}\n"
            "]\n";
        QFile file(goalsPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(json), qint64(json.size()));
        file.close();

        GoalsGuard goals(jiwei_goals_load(goalsPath.toUtf8().constData()));
        QVERIFY(!goals.isNull());
        HandleGuard<jiwei_timeline_free> timeline(
            jiwei_timeline_query(goals.get(), QByteArrayLiteral("g1").constData()));
        QVERIFY(!timeline.isNull());
        QCOMPARE(jiwei_timeline_rows(timeline.get(), nullptr, 0), 1);
        const jiwei_timeline_row_t *row = nullptr;
        QCOMPARE(jiwei_timeline_rows(timeline.get(), &row, 1), 1);
        QVERIFY(row != nullptr);

        const QList<TimelineAttachment> attachments = timelineAttachmentsFromText(
            FfiString(jiwei_timeline_attachments(timeline.get(), 0)).value());
        QCOMPARE(attachments.size(), 3); // **一项都没少**
        QCOMPARE(attachments.at(0), image(QStringLiteral("images/gone.png")));
        QCOMPARE(attachments.at(1), video(QStringLiteral("D:/影片/没了.mp4")));
        QCOMPARE(attachments.at(2), other(QStringLiteral("D:/文档/没了.pdf")));

        // 这三项的**文件真的都不在**（否则这条测试就没验到"丢了"这件事），而它们照样在数据里；
        // 呈现那一层才把它们算成"丢失"（3 项）。
        for (const TimelineAttachment &attachment : attachments) {
            QVERIFY2(!QFileInfo::exists(attachmentFullPath(dir.path(), attachment.path)),
                     qPrintable(attachment.path));
        }
        QCOMPARE(missingAttachments(attachments,
                                    [&dir](const TimelineAttachment &attachment) {
                                        return QFileInfo::exists(attachmentFullPath(
                                            dir.path(), attachment.path));
                                    })
                     .size(),
                 3);
        // 附件区里：三项**都在行那一处**（没有画面可画的缩略图，判据在 `attachment_area::plan`）
        QList<attachment_area::Entry> entries;
        for (const TimelineAttachment &attachment : attachments) {
            entries.append(attachment_area::entryOfAttachment(
                attachment,
                attachment_file_facts::measure(
                    attachmentFullPath(dir.path(), attachment.path))));
        }
        const attachment_area::Plan plan = attachment_area::plan(entries);
        QVERIFY(plan.thumbnails.isEmpty());
        QCOMPARE(plan.rows.size(), 3);
    }
};

QTEST_APPLESS_MAIN(MissingAttachmentTest)

#include "MissingAttachmentTest.moc"
