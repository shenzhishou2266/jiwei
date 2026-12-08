// 行内编辑会话（架构审查候选 01）的测试。
//
// 覆盖的是四个**静默**缺陷：reload 之后编辑卡绑到另一条记录、保存失败静默丢草稿、
// A 取消后进 B 的编辑带出 A 的文字、编辑能存出一条空记录。它们都不崩、也不报错，
// 只让用户以为做过的事没发生（或反之），所以必须有测试钉住。
//
// 这里不建时间线窗口：`EditSession` 是值对象，`TimelineTextEdit` 只是用来验"草稿守卫"
// 的边界（真控件才能走 `QPointer` 那条路）。

#include "controls/TimelineTextEdit.h"
#include "windows/EditSession.h"

#include <QTest>

namespace jiwei
{
namespace
{
TimelineRow row(int index, const QString &content,
                const QList<TimelineAttachment> &attachments = {})
{
    TimelineRow item;
    item.index = index;
    item.timestamp = 1700000000; // 核心给的时间戳与位置下标无关：删一条不会改它
    item.content = content;
    item.type = TimelineKind::kRecord;
    item.attachments = attachments;
    return item;
}

TimelineAttachment image(const QString &path)
{
    return TimelineAttachment{AttachmentKind::kImage, path};
}

/// 编辑卡里的图片编辑框只把粘贴/拖入的位图交给外部；测试不挂任何位图。
TimelineTextEdit *makeEditor()
{
    return new TimelineTextEdit([](const QList<QImage> &) {});
}
} // namespace

class EditSessionTest : public QObject
{
    Q_OBJECT

private slots:
    /// reload 之前上面少了一条：编辑对象的内容身份没变，但下标整体前移一位。
    /// 编辑态必须跟着**身份**走，不能停在旧下标上绑到另一条记录。
    void reloadRebindsIndexAfterRowAboveIsGone()
    {
        EditSession session;
        const QList<TimelineRow> before{row(0, QStringLiteral("第一条")),
                                        row(1, QStringLiteral("第二条")),
                                        row(2, QStringLiteral("正在编辑"))};
        session.begin(2, before.at(2));
        QVERIFY(session.active());
        QCOMPARE(session.index(), 2);

        // 外部删掉第一条：原 index 2 变成 1（内容身份不变）。
        const QList<TimelineRow> after{row(0, QStringLiteral("第二条")),
                                       row(1, QStringLiteral("正在编辑"))};
        const EditSession::EndResult result = session.rebindAfterReload(after);
        QVERIFY(!result.ended);
        QVERIFY(session.active());
        QCOMPARE(session.index(), 1);
        QVERIFY(session.ownsRow(1));
        QVERIFY(!session.ownsRow(0)); // 没有绑到前一条记录上
    }

    /// 编辑对象真的被删了：reload 退出编辑态（池行由窗口退役）。
    void reloadEndsWhenTheEditedRowIsGone()
    {
        EditSession session;
        session.begin(1, row(1, QStringLiteral("正在编辑")));

        const EditSession::EndResult result =
            session.rebindAfterReload({row(0, QStringLiteral("别的记录"))});
        QVERIFY(result.ended);
        QVERIFY(!session.active());
        QCOMPARE(result.rowIndex, 1);
        QVERIFY(session.storedKey().isEmpty());
    }

    /// 单行删除补丁：删在编辑行上面 → 下标前移；删的正是编辑行 → Gone。
    void removalPatchShiftsOrEndsTheSession()
    {
        EditSession shifted;
        shifted.begin(2, row(2, QStringLiteral("编辑中")));
        const EditSession::EndResult shiftedResult = shifted.afterRowRemoved(0);
        QVERIFY(!shiftedResult.ended);
        QVERIFY(shifted.active());
        QCOMPARE(shifted.index(), 1);

        const EditSession::EndResult goneResult = shifted.afterRowRemoved(1);
        QVERIFY(goneResult.ended);
        QVERIFY(!shifted.active());
    }

    /// 保存失败：编辑态、附件、草稿都留着；调用方只清这一次写出的图片。
    void failedSaveKeepsTheSessionAndDraft()
    {
        EditSession session;
        session.begin(1, row(1, QStringLiteral("原内容"),
                             {image(QStringLiteral("images/stored.png"))}));
        session.mutablePendingAttachments().append(
            pendingReference(AttachmentKind::kVideo, QStringLiteral("D:/video.mp4")));
        TimelineTextEdit *editor = makeEditor();
        editor->setPlainText(QStringLiteral("改了一半的内容"));
        session.setEditor(editor);

        const EditSession::EndResult result = session.end(EditSession::EndReason::Failed);
        QVERIFY(!result.ended);
        QVERIFY(session.active());
        QCOMPARE(session.index(), 1);
        QCOMPARE(session.keptAttachments().size(), 1);
        QCOMPARE(session.pendingAttachments().size(), 1);
        QCOMPARE(session.editor(), editor);
        QCOMPARE(session.draftText(QStringLiteral("原内容")),
                 QStringLiteral("改了一半的内容"));
        delete editor;
    }

    /// A 取消 → 同一次回调里进 B 的编辑：B 的编辑卡不能读到 A 编辑器里的文字。
    void nextSessionDoesNotInheritThePreviousText()
    {
        EditSession session;
        const TimelineRow a = row(0, QStringLiteral("A 的原内容"));
        const TimelineRow b = row(1, QStringLiteral("B 的原内容"));

        session.begin(0, a);
        TimelineTextEdit *editorA = makeEditor();
        editorA->setPlainText(QStringLiteral("A 打到一半"));
        session.setEditor(editorA);
        QCOMPARE(session.draftText(a.content), QStringLiteral("A 打到一半"));

        session.end(EditSession::EndReason::Cancelled);
        QCOMPARE(session.editor(), nullptr);
        // 会话结束：即使 A 的控件还活着（走 deleteLater），也不该再被当成草稿来源。
        QCOMPARE(session.draftText(b.content), b.content);

        session.begin(1, b);
        QCOMPARE(session.draftText(b.content), b.content);
        TimelineTextEdit *editorB = makeEditor();
        editorB->setPlainText(QStringLiteral("B 的文字"));
        session.setEditor(editorB);
        QCOMPARE(session.draftText(b.content), QStringLiteral("B 的文字"));
        delete editorB;
        delete editorA;
    }

    /// "有没有东西可存"与添加面板 / 快速记录窗同一份判据：正文非空**或**至少一项附件。
    /// 编辑不再能存出一条空记录（正文删空、附件也全摘掉之后保存 = 什么都不写）。
    void emptyEntryIsRejectedByTheSameRule()
    {
        EditSession session;
        session.begin(0, row(0, QString()));

        QVERIFY(!session.canSave(QString()));
        QVERIFY(!session.canSave(QStringLiteral("   \n\t ")));
        QVERIFY(session.canSave(QStringLiteral("写了一句")));

        session.mutablePendingAttachments().append(
            pendingReference(AttachmentKind::kVideo, QStringLiteral("D:/video.mp4")));
        QVERIFY(session.canSave(QString())); // 只挂附件也算有内容

        session.mutablePendingAttachments().clear();
        QVERIFY(!session.canSave(QString()));
        session.mutableKeptAttachments().append(image(QStringLiteral("images/a.png")));
        QVERIFY(session.canSave(QStringLiteral("   "))); // 留着的已存附件同样算
    }

    /// 取消把待存项交回去（录音文件要跟着删），并且会话清空。
    void cancelReleasesPendingVoiceForDeletion()
    {
        EditSession session;
        session.begin(0, row(0, QStringLiteral("正在编辑")));
        session.mutablePendingAttachments().append(
            pendingReference(AttachmentKind::kVoice, QStringLiteral("recordings/a.m4a")));

        const EditSession::EndResult result = session.end(EditSession::EndReason::Cancelled);
        QVERIFY(result.ended);
        QVERIFY(result.discardPendingVoiceFiles);
        QCOMPARE(result.releasedPendingAttachments.size(), 1);
        QVERIFY(session.pendingAttachments().isEmpty());
        QVERIFY(!session.active());
    }

    /// 重新定位附件之后：存储态身份与"还留着的已存附件"一起换。
    void relocationRebindsTheStoredIdentityAndKeptList()
    {
        EditSession session;
        session.begin(0, row(0, QStringLiteral("正文"),
                             {image(QStringLiteral("images/old.png"))}));

        TimelineRow relocated = row(0, QStringLiteral("正文"),
                                    {image(QStringLiteral("images/new.png"))});
        session.rebindAfterRelocation(relocated, relocated.attachments);
        QCOMPARE(session.index(), 0);
        QCOMPARE(session.storedKey(), timelineRowKey(relocated));
        QCOMPARE(session.keptAttachments(), relocated.attachments);
    }
};

} // namespace jiwei

QTEST_MAIN(jiwei::EditSessionTest)

#include "EditSessionTest.moc"
