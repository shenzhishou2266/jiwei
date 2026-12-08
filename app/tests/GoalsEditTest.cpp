// 目标写会话（`GoalRepository::Edit`）的单元测试。
//
// 这一层此前没有任何测试，因为它根本不存在：写路径散在页面里（`openForWrite()` + 裸
// `jiwei_goals_*`，每处十行仪式，返回值几乎都没读）。收成 `edit()` + `Edit` 之后，
// 写入第一次有了一个可以直接调用的接口面——本测试就打在这个面上：
//
//   - 六种变更各自走通，并且**效果能在下次读快照里看到**（不是只看返回值）；
//   - 载荷语义：新建回 id、删除回被删子树 id、重复目标回新的完成次数；
//   - **失败传播**：核心拒绝时 success=false 且 error 非空（此前那些调用点直接静默 return）。
//
// 数据目录用隔离的 APPDATA（与 build/test-e2e.ps1 同一条路子），所以不会碰真实设置与数据。
#include <QDir>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

#include "appcontext.h"
#include "data/DataChange.h"
#include "data/GoalRepository.h"
#include "windows/TimelineRows.h" // TimelineKind：时间线条目分类的具名编号

#include <cstdint>

using namespace jiwei;

namespace
{
/// 指向隔离数据目录：必须在第一次访问 Settings / AppContext **之前**设好
/// （Settings 单例在首次取用时才读 %APPDATA%）。
bool isolateAppData(const QString &root)
{
    QDir().mkpath(root + QStringLiteral("/积微"));
    qputenv("APPDATA", root.toUtf8());
    return true;
}

QString findId(const QVector<GoalRow> &rows, const QString &title)
{
    for (const GoalRow &row : rows) {
        if (row.title == title) {
            return row.id;
        }
    }
    return QString();
}

/// 时间线条目的**回读**（与窗口 reload 同一条真实路径：目标句柄 → 时间线句柄 → 批行 → 编码文本）。
/// 写会话的测试要断言"真的写进去了"，而不是只看写会话的返回值自证。
struct TimelineReadback
{
    int index = -1;
    qint64 timestamp = 0;
    int type = 0;
    QString content;
    QStringList attachments; // 每项 `类别号,路径` 原文（与 `jiwei_timeline_add` 同一约定）
};

QVector<TimelineReadback> readTimeline(const AppContext &context, const QString &goalId)
{
    QVector<TimelineReadback> rows;
    GoalsGuard goals = context.goals->openForWrite();
    if (goals.isNull()) {
        return rows;
    }
    HandleGuard<jiwei_timeline_free> timeline(
        jiwei_timeline_query(goals.get(), goalId.toUtf8().constData()));
    if (timeline.isNull()) {
        return rows;
    }
    const int count = qMax(0, jiwei_timeline_rows(timeline.get(), nullptr, 0));
    QVector<const jiwei_timeline_row_t *> pointers(count);
    if (count > 0) {
        jiwei_timeline_rows(timeline.get(), pointers.data(), count);
    }
    for (int i = 0; i < count; ++i) {
        const jiwei_timeline_row_t *row = pointers.at(i);
        if (row == nullptr) {
            continue;
        }
        TimelineReadback readback;
        readback.index = row->index;
        readback.timestamp = row->timestamp;
        readback.type = row->entry_type;
        readback.content = row->content != nullptr
                               ? QString::fromUtf8(row->content, row->content_len)
                               : QString();
        readback.attachments = FfiString(jiwei_timeline_attachments(timeline.get(), i))
                                   .value()
                                   .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        rows.append(readback);
    }
    return rows;
}

/// 回读行 → 写会话要的基线指纹（与 `TimelineWindow` / `GoalRepository` 同一条累计函数）。
/// 测试里独立走一遍真实回读，才验得到"数据层那一趟读"与"界面手上那份"确实是同一个值。
quint64 timelineDigestOf(const QVector<TimelineReadback> &rows)
{
    quint64 digest = kTimelineDigestSeed;
    for (const TimelineReadback &row : rows) {
        digest = timelineEntryDigest(
            digest, row.index, row.timestamp, row.type, row.content,
            timelineAttachmentsFromText(row.attachments.join(QLatin1Char('\n'))));
    }
    return digest;
}

/// 某条内容在时间线里的下标（按值找；不存在返回 -1）。
int indexOfContent(const QVector<TimelineReadback> &rows, const QString &content)
{
    for (int i = 0; i < rows.size(); ++i) {
        if (rows.at(i).content == content) {
            return i;
        }
    }
    return -1;
}
} // namespace

class GoalsEditTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_dir = new QTemporaryDir;
        QVERIFY(m_dir->isValid());
        QVERIFY(isolateAppData(m_dir->path()));
        m_context = AppContext::load();
        QVERIFY(m_context != nullptr);
    }

    void cleanupTestCase()
    {
        m_context.reset();
        delete m_dir;
        m_dir = nullptr;
    }

    void init()
    {
        // 每个用例都从"只有全局目标"开始，互不干扰。
        QFile::remove(m_context->goalsPath);
        QFile::remove(m_context->sessionsPath);
        // 本测试直接改文件，绕过了监视器的检测；先把基线/指纹对齐到"文件已删"，
        // 否则带指纹的读会命中上一用例留下的读快照（ADR-0151 的失效窗口，测试里不该靠它）。
        m_context->watcher->rebase();
        m_context->syncGoalsStamp();
        bool ok = false;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            ok = edit.ensureGlobalGoal().success;
        });
        QVERIFY(ok);
    }

    // ---- 走通六种变更 ----

    void addUpdateStatusAndRemove()
    {
        QString rootId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult added =
                edit.addRootGoal(QStringLiteral("写会话根目标"), QStringLiteral("描述"), 1);
            QVERIFY(added.success);
            QVERIFY(!added.id.isEmpty());
            rootId = added.id;
        });

        // 效果要能在下一次读快照里看到（而不是只看返回值）
        QCOMPARE(findId(m_context->goals->snapshot().flattenRows(), QStringLiteral("写会话根目标")),
                 rootId);

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.updateFields(rootId, QStringLiteral("改名后"), QStringLiteral("新描述"),
                                      QStringLiteral("过程"), QStringLiteral("结果"), 1)
                        .success);
        });
        const QVector<GoalRow> renamed = m_context->goals->snapshot().flattenRows();
        QVERIFY(findId(renamed, QStringLiteral("改名后")) == rootId);

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.changeStatus(rootId, GoalStatusAction::Complete).success);
        });
        bool isCompleted = false;
        for (const GoalRow &row : m_context->goals->snapshot().flattenRows()) {
            if (row.id == rootId) {
                isCompleted = row.status == 1; // 已完成
            }
        }
        QVERIFY(isCompleted);

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult removed = edit.removeSubtree(rootId);
            QVERIFY(removed.success);
            QCOMPARE(removed.removedIds, QStringList{rootId});
        });
        QVERIFY(findId(m_context->goals->snapshot().flattenRows(), QStringLiteral("改名后")).isEmpty());
    }

    // ---- 只提交脏字段（ADR-0164）----

    /// masked 只写置位的字段；参数里未置位的值（这里故意写成空串/坏类型）不能生效。
    void maskedUpdateChangesOnlyTheSetFields()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult added =
                edit.addRootGoal(QStringLiteral("详情标题"), QStringLiteral("详情描述"), 1);
            QVERIFY(added.success);
            goalId = added.id;
            QVERIFY(edit.updateFields(goalId, QStringLiteral("详情标题"),
                                      QStringLiteral("详情描述"), QStringLiteral("原过程"),
                                      QStringLiteral("原结果"), 1)
                        .success);
        });
        QVERIFY(!goalId.isEmpty());

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.updateFieldsMasked(goalId, goalFieldBit(GoalField::Title),
                                            QStringLiteral("新标题"), QString(),
                                            QString(), QString(), 9)
                        .success);
        });

        GoalRepository::Snapshot snapshot = m_context->goals->snapshot();
        QCOMPARE(snapshot.field(goalId, 0), QStringLiteral("新标题"));
        QCOMPARE(snapshot.field(goalId, 1), QStringLiteral("详情描述"));
        QCOMPARE(snapshot.field(goalId, 2), QStringLiteral("原过程"));
        QCOMPARE(snapshot.field(goalId, 3), QStringLiteral("原结果"));
        for (const GoalRow &row : snapshot.flattenRows()) {
            if (row.id == goalId) {
                QCOMPARE(row.goalType, 1);
            }
        }
    }

    /// 未置位字段保留**磁盘上的最新值**：句柄打开后另一个写入者改了四格，本次只写标题，
    /// 不能把别处刚写的内容打回详情窗打开时的旧快照。
    void maskedUpdateKeepsExternalValuesForUnsetFields()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("旧标题"), QStringLiteral("旧描述"), 1).id;
        });
        QVERIFY(!goalId.isEmpty());
        // 先让 C++ 侧记住一代指纹（模拟详情窗打开时那份快照的来历）。
        QVERIFY(m_context->goals->snapshot().isValid());

        // 外部写入者：直接走不带指纹的 FFI 句柄改掉四格，绕过 C++ 的 goalsStamp。
        const QByteArray goalsPath = m_context->goalsPath.toUtf8();
        GoalsGuard external(jiwei_goals_load(goalsPath.constData()));
        QVERIFY(!external.isNull());
        const QByteArray idBytes = goalId.toUtf8();
        const QByteArray oldTitle = QStringLiteral("旧标题").toUtf8();
        const QByteArray externalDescription = QStringLiteral("外部描述").toUtf8();
        const QByteArray externalProcess = QStringLiteral("外部过程").toUtf8();
        const QByteArray externalResult = QStringLiteral("外部结果").toUtf8();
        QVERIFY(jiwei_goals_update_fields(external.get(), idBytes.constData(),
                                          oldTitle.constData(), externalDescription.constData(),
                                          externalProcess.constData(), externalResult.constData(), 2,
                                          nullptr)
                != 0);

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.updateFieldsMasked(goalId, goalFieldBit(GoalField::Title),
                                            QStringLiteral("新标题"),
                                            QStringLiteral("详情窗旧描述"),
                                            QStringLiteral("详情窗旧过程"),
                                            QStringLiteral("详情窗旧结果"), 0)
                        .success);
        });

        GoalRepository::Snapshot snapshot = m_context->goals->snapshot();
        QCOMPARE(snapshot.field(goalId, 0), QStringLiteral("新标题"));
        QCOMPARE(snapshot.field(goalId, 1), QStringLiteral("外部描述"));
        QCOMPARE(snapshot.field(goalId, 2), QStringLiteral("外部过程"));
        QCOMPARE(snapshot.field(goalId, 3), QStringLiteral("外部结果"));
        for (const GoalRow &row : snapshot.flattenRows()) {
            if (row.id == goalId) {
                QCOMPARE(row.goalType, 2);
            }
        }
    }

    /// 空 mask 是 no-op：成功返回，但文件一个字节都不变（不触发数据变更通知）。
    void maskedUpdateWithEmptyMaskWritesNothing()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("不写盘"), QString(), 1).id;
        });
        QVERIFY(!goalId.isEmpty());

        QFile file(m_context->goalsPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray before = file.readAll();
        file.close();

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.updateFieldsMasked(goalId, 0, QStringLiteral("不该写入"),
                                            QStringLiteral("不该写入"), QStringLiteral("不该写入"),
                                            QStringLiteral("不该写入"), 2)
                        .success);
        });

        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), before);
    }

    /// 校验失败不落盘：未知目标 / 未知类型都返回失败，文件保持原样。
    void maskedUpdateValidationFailureLeavesTheFileAlone()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("校验"), QString(), 1).id;
        });
        QVERIFY(!goalId.isEmpty());

        QFile file(m_context->goalsPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray before = file.readAll();
        file.close();

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult missing =
                edit.updateFieldsMasked(QStringLiteral("no-such-goal"),
                                        goalFieldBit(GoalField::Title), QStringLiteral("新标题"),
                                        QString(), QString(), QString(), 0);
            QVERIFY(!missing.success);
            QVERIFY(!missing.error.isEmpty());

            const MutationResult badType =
                edit.updateFieldsMasked(goalId, goalFieldBit(GoalField::GoalType), QString(),
                                        QString(), QString(), QString(), 9);
            QVERIFY(!badType.success);
            QVERIFY(!badType.error.isEmpty());
        });

        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), before);
    }

    /// 写会话结束要把**写出的指纹**交给 `goalsStamp`（ADR-0151）：Watcher 稍后的自写回声
    /// 会让下一次读命中写后发布的快照，而不是再解析一遍。
    void editPublishesTheNewStampAfterWriting()
    {
        jiwei_goals_snapshot_reset();
        QByteArray resultStamp;
        const QString rootId = [this, &resultStamp]() {
            QString id;
            m_context->goals->edit([&](GoalRepository::Edit &edit) {
                const MutationResult added =
                    edit.addRootGoal(QStringLiteral("写后立刻读"), QString(), 1);
                QVERIFY(added.success);
                id = added.id;
                resultStamp = added.savedStamp;
            });
            return id;
        }();
        QVERIFY(!rootId.isEmpty());

        // 写会话已经 flush 并 rebase：指纹必须等于磁盘现状。
        QCOMPARE(m_context->goalsStamp, stampOf(m_context->goalsPath).hash);
        // 同一次写出的指纹也随结果交回（架构审查候选 10：时间线用它对齐 Watcher 基线，
        // 不必在 GUI 线程把 goals.json 读回来再哈希一遍）。
        QCOMPARE(resultStamp, stampOf(m_context->goalsPath).hash);
        // 写会话自己的那次加载解析了一次；之后的读应命中，不再解析第二次。
        QVERIFY(m_context->goals->snapshot().isValid());
        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t entries = 0;
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(misses, uint64_t(1));
        QCOMPARE(hits, uint64_t(1));
        QVERIFY(entries >= uint64_t(1));

        jiwei_goals_snapshot_reset();
    }

    void addChildReportsParentAndId()
    {        QString rootId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            rootId = edit.addRootGoal(QStringLiteral("父目标"), QString(), 1).id;
        });
        QVERIFY(!rootId.isEmpty());

        QString childId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult child =
                edit.addSubGoal(rootId, QStringLiteral("子目标"), QString(), 1);
            QVERIFY(child.success);
            childId = child.id;
        });
        QVERIFY(!childId.isEmpty());
        QVERIFY(childId != rootId);

        // 子目标确实挂在这个父下：删除父目标要级联把子目标一起带走
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult removed = edit.removeSubtree(rootId);
            QVERIFY(removed.success);
            QCOMPARE(QSet<QString>(removed.removedIds.begin(), removed.removedIds.end()),
                     QSet<QString>({rootId, childId}));
        });
    }

    void setParentMovesSubtree()
    {
        QString firstId;
        QString secondId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            firstId = edit.addRootGoal(QStringLiteral("甲"), QString(), 1).id;
            secondId = edit.addRootGoal(QStringLiteral("乙"), QString(), 1).id;
        });
        QVERIFY(!firstId.isEmpty() && !secondId.isEmpty());

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.setParent(firstId, secondId).success);
        });
        // 挂靠后甲应带 depth>=1（不是根了）
        bool nested = false;
        for (const GoalRow &row : m_context->goals->snapshot().flattenRows()) {
            if (row.id == firstId) {
                nested = row.depth >= 1;
            }
        }
        QVERIFY(nested);

        // 置顶（空父 = NULL）后回到根
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.setParent(firstId, QString()).success);
        });
        for (const GoalRow &row : m_context->goals->snapshot().flattenRows()) {
            if (row.id == firstId) {
                QCOMPARE(row.depth, 0);
            }
        }
    }

    void incrementRecurringReportsNewCount()
    {
        QString recurringId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            // type 2 = 重复目标
            recurringId = edit.addRootGoal(QStringLiteral("重复目标"), QString(), 2).id;
        });
        QVERIFY(!recurringId.isEmpty());

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult first = edit.incrementRecurring(recurringId);
            QVERIFY(first.success);
            QCOMPARE(first.quantity, 1);
            const MutationResult second = edit.incrementRecurring(recurringId);
            QVERIFY(second.success);
            QCOMPARE(second.quantity, 2);
        });
    }

    // ---- 失败传播（此前这些分支静默 return）----

    void appendProcessAnalysisKeepsOtherFields()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult added =
                edit.addRootGoal(QStringLiteral("process-goal"), QStringLiteral("desc"), 1);
            QVERIFY(added.success);
            goalId = added.id;
            QVERIFY(edit.updateFields(goalId, QStringLiteral("process-goal"),
                                      QStringLiteral("desc"), QStringLiteral("old-process"),
                                      QStringLiteral("old-result"), 1)
                        .success);
        });

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.appendProcessAnalysis(goalId, QStringLiteral("first")).success);
        });
        {
            GoalRepository::Snapshot snapshot = m_context->goals->snapshot();
            QCOMPARE(snapshot.field(goalId, 0), QStringLiteral("process-goal"));
            QCOMPARE(snapshot.field(goalId, 1), QStringLiteral("desc"));
            QCOMPARE(snapshot.field(goalId, 2), QStringLiteral("old-process\n\nfirst"));
            QCOMPARE(snapshot.field(goalId, 3), QStringLiteral("old-result"));
        }

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.appendProcessAnalysis(goalId, QStringLiteral("second")).success);
            QVERIFY(!edit.appendProcessAnalysis(goalId, QStringLiteral("   ")).success);
            QVERIFY(!edit.appendProcessAnalysis(QStringLiteral("no-such-goal"),
                                                QStringLiteral("ignored")).success);
        });
        QCOMPARE(m_context->goals->snapshot().field(goalId, 2),
                 QStringLiteral("old-process\n\nfirst\n\nsecond"));
    }

    void unknownGoalReportsFailureWithReason()
    {
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult result =
                edit.changeStatus(QStringLiteral("不存在的目标"), GoalStatusAction::Complete);
            QVERIFY(!result.success);
            QCOMPARE(result.error.isEmpty(), false);

            const MutationResult removed = edit.removeSubtree(QStringLiteral("不存在的目标"));
            QVERIFY(!removed.success);
            QVERIFY(!removed.error.isEmpty());

            const MutationResult child =
                edit.addSubGoal(QStringLiteral("不存在的父"), QStringLiteral("x"), QString(), 1);
            QVERIFY(!child.success);
            QVERIFY(!child.error.isEmpty());
        });
    }

    void saveRewritesTheSameFile()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("待重写"), QString(), 1).id;
        });
        QVERIFY(!goalId.isEmpty());

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.save().success);
        });
        // 重写之后内容还在（save 是"原样写回"，不是清空）
        QVERIFY(!findId(m_context->goals->snapshot().flattenRows(), QStringLiteral("待重写")).isEmpty());
    }

    // ---- 时间线条目写入（候选 2：两窗的五个写入点收进同一个写会话，ADR-0039）----

    void timelineAddGoesThroughTheWriteSession()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("时间线目标"), QString(), 1).id;
        });
        QVERIFY(!goalId.isEmpty());

        // 新增：成功、没有失败原因、也没有"要清的文件"（新增不换下来任何东西）
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult added =
                edit.addTimelineEntry(goalId, QStringLiteral("第一段"), TimelineKind::kRecord,
                                      {TimelineAttachment{AttachmentKind::kImage,
                                                          QStringLiteral("images/a.png")}});
            QVERIFY(added.success);
            QVERIFY(added.error.isEmpty());
            QVERIFY(added.removedAttachments.isEmpty());
        });

        // 效果要能在**真实回读**里看到（不是只看返回值）。新目标自带一条"目标已创建"的系统
        // 条目，用户写的那条接在末尾（顺序 = 添加顺序）。
        const QVector<TimelineReadback> rows = readTimeline(*m_context, goalId);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).content, QStringLiteral("目标已创建"));
        QCOMPARE(rows.at(1).content, QStringLiteral("第一段"));
        QCOMPARE(rows.at(1).attachments, QStringList{QStringLiteral("0,images/a.png")});
    }

    void timelineUpdateReportsCleanableAttachments()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("时间线目标"), QString(), 1).id;
            QVERIFY(edit.addTimelineEntry(goalId, QStringLiteral("原文"), TimelineKind::kRecord,
                                          {TimelineAttachment{AttachmentKind::kImage,
                                                              QStringLiteral("images/a.png")}})
                        .success);
        });
        QVERIFY(!goalId.isEmpty());

        // 用户那一条在下标里的位置：新目标自带的"目标已创建"占着 0，所以要按内容找。
        const int index = indexOfContent(readTimeline(*m_context, goalId), QStringLiteral("原文"));
        QVERIFY(index >= 0);

        // 只改正文、附件原样带回去：成功，且没有要清的文件（"拿到空串"与"没拿到"在这里是两回事）
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult updated = edit.updateTimelineEntry(
                goalId, index, QStringLiteral("改过的正文"),
                {TimelineAttachment{AttachmentKind::kImage, QStringLiteral("images/a.png")}});
            QVERIFY(updated.success);
            QVERIFY(updated.removedAttachments.isEmpty());
        });

        // 把附件换掉：核心交回**被换下来的自产附件**（调用方据此清文件；载荷已经解码）
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult updated =
                edit.updateTimelineEntry(goalId, index, QStringLiteral("改过的正文"), {});
            QVERIFY(updated.success);
            QCOMPARE(updated.removedAttachments,
                     (QList<TimelineAttachment>{TimelineAttachment{
                         AttachmentKind::kImage, QStringLiteral("images/a.png")}}));
        });

        const QVector<TimelineReadback> rows = readTimeline(*m_context, goalId);
        QCOMPARE(rows.size(), 2); // 系统那条没被碰到
        QCOMPARE(rows.at(0).content, QStringLiteral("目标已创建"));
        QCOMPARE(rows.at(1).content, QStringLiteral("改过的正文"));
        QVERIFY(rows.at(1).attachments.isEmpty());
    }

    void timelineDeleteReportsCleanableAttachments()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("时间线目标"), QString(), 1).id;
            QVERIFY(edit.addTimelineEntry(goalId, QStringLiteral("要删的那条"),
                                          TimelineKind::kRecord,
                                          {TimelineAttachment{AttachmentKind::kImage,
                                                              QStringLiteral("images/gone.png")}})
                        .success);
        });
        QVERIFY(!goalId.isEmpty());

        const int index =
            indexOfContent(readTimeline(*m_context, goalId), QStringLiteral("要删的那条"));
        QVERIFY(index >= 0);

        // 删除：成功，并交回这条**不再被引用、可以清文件**的附件（载荷已解码）
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult removed = edit.deleteTimelineEntry(goalId, index);
            QVERIFY(removed.success);
            QCOMPARE(removed.removedAttachments,
                     (QList<TimelineAttachment>{TimelineAttachment{
                         AttachmentKind::kImage, QStringLiteral("images/gone.png")}}));
        });

        // 真的删掉了：只剩新目标自带的那条系统条目；同一个下标再删是失败 + 有原因
        const QVector<TimelineReadback> rows = readTimeline(*m_context, goalId);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.at(0).content, QStringLiteral("目标已创建"));
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult again = edit.deleteTimelineEntry(goalId, index);
            QVERIFY(!again.success);
            QVERIFY(!again.error.isEmpty());
        });
    }

    void timelineWriteResultCarriesTheAffectedRowForOneRowPatch()
    {
        // 架构审查候选 03：写会话在同一个句柄上把"受影响的那一行 / 下标"交回，界面据此
        // 只重建那一行。这里钉住三件事：载荷的形状、写后回读是真的、基线对不上时**不给补丁**。
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("时间线目标"), QString(), 1).id;
        });
        QVERIFY(!goalId.isEmpty());

        const QVector<TimelineReadback> before = readTimeline(*m_context, goalId);
        const quint64 beforeDigest = timelineDigestOf(before);

        MutationResult added;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            added = edit.addTimelineEntry(
                goalId, QStringLiteral("补丁新增"), TimelineKind::kThought,
                {TimelineAttachment{AttachmentKind::kOther, QStringLiteral("C:/报告.docx")}},
                beforeDigest);
        });
        QVERIFY(added.success);
        QVERIFY(added.timelineChange == MutationResult::TimelineChange::Added);
        QVERIFY(added.timelineBaseMatched);
        QCOMPARE(added.timelineIndex, before.size());
        QCOMPARE(added.timelineCount, before.size() + 1);
        QCOMPARE(added.timelineEntry.index, added.timelineIndex);
        QCOMPARE(added.timelineEntry.content, QStringLiteral("补丁新增"));
        QCOMPARE(added.timelineEntry.type, TimelineKind::kThought);
        QCOMPARE(added.timelineEntry.attachments,
                 (QList<TimelineAttachment>{TimelineAttachment{AttachmentKind::kOther,
                                                               QStringLiteral("C:/报告.docx")}}));

        const QVector<TimelineReadback> afterAdd = readTimeline(*m_context, goalId);
        QCOMPARE(afterAdd.size(), before.size() + 1);
        QCOMPARE(afterAdd.last().content, added.timelineEntry.content);
        QCOMPARE(afterAdd.last().timestamp, added.timelineEntry.timestamp);

        MutationResult updated;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            updated = edit.updateTimelineEntry(
                goalId, added.timelineIndex, QStringLiteral("补丁改过"), {}, timelineDigestOf(afterAdd));
        });
        QVERIFY(updated.success);
        QVERIFY(updated.timelineChange == MutationResult::TimelineChange::Updated);
        QVERIFY(updated.timelineBaseMatched);
        QCOMPARE(updated.timelineIndex, added.timelineIndex);
        QCOMPARE(updated.timelineCount, afterAdd.size());
        QCOMPARE(updated.timelineEntry.content, QStringLiteral("补丁改过"));
        QVERIFY(updated.timelineEntry.attachments.isEmpty());
        // 更新不动时间戳：界面那一行按同一把身份键仍然对得上。
        QCOMPARE(updated.timelineEntry.timestamp, added.timelineEntry.timestamp);

        const QVector<TimelineReadback> afterUpdate = readTimeline(*m_context, goalId);
        MutationResult removed;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            removed = edit.deleteTimelineEntry(goalId, updated.timelineIndex,
                                               timelineDigestOf(afterUpdate));
        });
        QVERIFY(removed.success);
        QVERIFY(removed.timelineChange == MutationResult::TimelineChange::Removed);
        QVERIFY(removed.timelineBaseMatched);
        QCOMPARE(removed.timelineIndex, updated.timelineIndex);
        QCOMPARE(removed.timelineCount, afterUpdate.size() - 1);
        QVERIFY(removed.timelineEntry.index < 0); // 删除没有"写后那一行"

        // 基线对不上：写还是照写，但**不许**把返回值当补丁（界面会回落整份 reload）。
        const QVector<TimelineReadback> finalRows = readTimeline(*m_context, goalId);
        MutationResult stale;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            stale = edit.addTimelineEntry(goalId, QStringLiteral("基线过期"),
                                          TimelineKind::kRecord, {},
                                          timelineDigestOf(finalRows) ^ 0x1ULL);
        });
        QVERIFY(stale.success);
        QVERIFY(stale.timelineChange == MutationResult::TimelineChange::Added);
        QVERIFY(!stale.timelineBaseMatched);
    }

    void timelineWriteFailuresReportReason()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            goalId = edit.addRootGoal(QStringLiteral("时间线目标"), QString(), 1).id;
        });
        QVERIFY(!goalId.isEmpty());

        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            // 未知类别号：核心写入侧拒绝（与解码侧同一个判据），失败要有原因
            const MutationResult bad =
                edit.addTimelineEntry(goalId, QStringLiteral("x"), TimelineKind::kRecord,
                                      {TimelineAttachment{/*kind=*/9,
                                                          QStringLiteral("images/x.png")}});
            QVERIFY(!bad.success);
            QVERIFY(!bad.error.isEmpty());

            // 越界的行下标：更新同样收成 failure + 原因
            const MutationResult missing =
                edit.updateTimelineEntry(goalId, 99, QStringLiteral("x"), {});
            QVERIFY(!missing.success);
            QVERIFY(!missing.error.isEmpty());
        });
    }

private:
    QTemporaryDir *m_dir = nullptr;
    std::unique_ptr<AppContext> m_context;
};

QTEST_MAIN(GoalsEditTest)
#include "GoalsEditTest.moc"
