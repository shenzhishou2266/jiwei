// 扁平行批次接口（`FlatGoalsGuard::rows()`）的测试。
//
// 覆盖的是候选 1 那次 ABI 收窄最容易出错的地方：**字段对应**。此前每个字段一条 getter，
// 名字就在调用点上；现在一条 `jiwei_flat_goals_batch` 填 15 个字段的结构体，字段顺序或
// 类型写错了编译器不会说话，只会表现为"某列显示了别人的值"。
//
// 测试走**真实路径**：写一份 goals.json → GoalRepository::snapshot() → queryRows()，
// 断言装出来的 GoalRow 与输入 JSON 逐字段一致。

#include "appcontext.h"
#include "data/DataChange.h"
#include "data/GoalRepository.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <cstdint>

namespace jiwei
{

class GoalRowsBatchTest : public QObject
{
    Q_OBJECT

private:
    /// 造一份含父子层级与重复标题的目标数据（重复标题用来顺带核对核心算的 displayTitle）。
    static QString writeGoals(const QTemporaryDir &dir)
    {
        const QString path = dir.filePath(QStringLiteral("goals.json"));
        const QByteArray json = R"JSON([
  {
    "Id": "global-goal", "Title": "全局目标", "Description": "", "ProcessAnalysis": "",
    "ResultFeedback": "", "Status": 0, "Type": 0, "TotalElapsedSeconds": 0,
    "RecurringCompletionCount": 0, "Children": [], "Timeline": []
  },
  {
    "Id": "root-a", "Title": "写文档", "Description": "", "ProcessAnalysis": "",
    "ResultFeedback": "", "Status": 0, "Type": 1, "TotalElapsedSeconds": 1200,
    "RecurringCompletionCount": 0,
    "Children": [
      {
        "Id": "child-a", "Title": "写文档", "Description": "", "ProcessAnalysis": "",
        "ResultFeedback": "", "Status": 1, "Type": 1, "TotalElapsedSeconds": 600,
        "RecurringCompletionCount": 0, "Children": [], "Timeline": []
      }
    ],
    "Timeline": []
  },
  {
    "Id": "root-b", "Title": "练听力", "Description": "", "ProcessAnalysis": "",
    "ResultFeedback": "", "Status": 3, "Type": 2, "TotalElapsedSeconds": 300,
    "RecurringCompletionCount": 5, "Children": [], "Timeline": []
  }
])JSON";
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            return QString();
        }
        file.write(json);
        file.close();
        return path;
    }

private slots:
    /// 全部行按 DFS 序返回，且每行的 15 个字段与 JSON 对应得上。
    void batchRowsMirrorEveryField()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!writeGoals(dir).isEmpty());

        AppContext context;
        context.goalsPath = dir.filePath(QStringLiteral("goals.json"));
        context.dataPath = dir.path();
        context.sessionsPath = dir.filePath(QStringLiteral("sessions.json"));
        GoalRepository repo(&context);

        const QVector<GoalRow> rows = repo.snapshot().flattenRows();
        QCOMPARE(rows.size(), 4); // 全局目标 + root-a + child-a + root-b

        // 全局目标（行 0）
        QCOMPARE(rows.at(0).id, QStringLiteral("global-goal"));
        QCOMPARE(rows.at(0).title, QStringLiteral("全局目标"));
        QCOMPARE(rows.at(0).status, 0);
        QCOMPARE(rows.at(0).goalType, 0);
        QCOMPARE(rows.at(0).depth, 0);

        // root-a（行 1）：累计时长来自自身，elapsedWithChildren 含子
        QCOMPARE(rows.at(1).id, QStringLiteral("root-a"));
        QCOMPARE(rows.at(1).title, QStringLiteral("写文档"));
        QCOMPARE(rows.at(1).status, 0);
        QCOMPARE(rows.at(1).goalType, 1);
        QCOMPARE(rows.at(1).depth, 0);
        QCOMPARE(rows.at(1).elapsedSeconds, 1200);
        QCOMPARE(rows.at(1).elapsedWithChildren, 1800); // 1200 + 600
        QVERIFY(rows.at(1).hasChildren);
        QVERIFY(!rows.at(1).isRecurring);

        // child-a（行 2）：depth 要对；parentId 在**扁平结果里刻意留空**
        // （flatten_into 填 None：扁平结果不参与"隶属于"独立展示，只有查询管线填它）。
        // 所以这里断言为空是核对既有口径，而不是漏测——真要它非空会改变
        // addParentGoalMenuItems 的"排除当前父目标"行为。
        QCOMPARE(rows.at(2).id, QStringLiteral("child-a"));
        QCOMPARE(rows.at(2).status, 1);
        QCOMPARE(rows.at(2).depth, 1);
        QVERIFY2(rows.at(2).parentId.isEmpty(), "扁平结果的 parentId 应刻意留空");

        // root-b（行 3）：重复目标 + 搁置
        QCOMPARE(rows.at(3).id, QStringLiteral("root-b"));
        QCOMPARE(rows.at(3).status, 3);
        QCOMPARE(rows.at(3).goalType, 2);
        QCOMPARE(rows.at(3).isRecurring, true);
        QCOMPARE(rows.at(3).recurringCount, 5);
        QVERIFY(!rows.at(3).hasChildren);
    }

    /// 重名去重的显示名由核心算（ADR-0003）：两个"写文档"应带创建时间后缀，唯一的保持原样。
    /// 这一条也能抓住"批次里 display_title 与 title 装反了"这类错位。
    void batchRowsCarryCoreComputedDisplayTitle()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!writeGoals(dir).isEmpty());

        AppContext context;
        context.goalsPath = dir.filePath(QStringLiteral("goals.json"));
        context.dataPath = dir.path();
        GoalRepository repo(&context);

        const QVector<GoalRow> rows = repo.snapshot().flattenRows();
        int duplicated = 0;
        int plain = 0;
        for (const GoalRow &row : rows) {
            if (row.title == QStringLiteral("写文档")) {
                // 重名的两行 displayTitle 应带 " (创建时间)" 后缀
                QVERIFY2(row.displayTitle.startsWith(QStringLiteral("写文档 (")),
                         qPrintable(row.displayTitle));
                ++duplicated;
            } else if (row.title == QStringLiteral("练听力")) {
                QCOMPARE(row.displayTitle, QStringLiteral("练听力"));
                ++plain;
            }
        }
        QCOMPARE(duplicated, 2);
        QCOMPARE(plain, 1);
    }

    /// 查询管线（tab 过滤）走同一批次接口：只取"已完成"时应只有 child-a。
    void queryRowsUsesBatchAndFiltersByTab()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!writeGoals(dir).isEmpty());

        AppContext context;
        context.goalsPath = dir.filePath(QStringLiteral("goals.json"));
        context.dataPath = dir.path();
        GoalRepository repo(&context);

        // tab=1 对应"已完成"（GoalStatus::Completed）
        const QVector<GoalRow> done = repo.snapshot().queryRows(1, QString(), 0, 1);
        QCOMPARE(done.size(), 1);
        QCOMPARE(done.at(0).id, QStringLiteral("child-a"));
        QCOMPARE(done.at(0).status, 1);
        // 与扁平结果相反：查询管线**会**填 parentId（GoalsPage 用它做 DFS 防串挂）
        QCOMPARE(done.at(0).parentId, QStringLiteral("root-a"));
    }

    /// aliveIds 走同一批次接口（此前每行一次 jiwei_flat_id + 逐串释放）。
    void aliveIdsUsesBatch()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!writeGoals(dir).isEmpty());

        AppContext context;
        context.goalsPath = dir.filePath(QStringLiteral("goals.json"));
        context.dataPath = dir.path();
        GoalRepository repo(&context);

        const QSet<QString> ids = repo.snapshot().aliveIds();
        QCOMPARE(ids.size(), 4);
        QVERIFY(ids.contains(QStringLiteral("global-goal")));
        QVERIFY(ids.contains(QStringLiteral("root-a")));
        QVERIFY(ids.contains(QStringLiteral("child-a")));
        QVERIFY(ids.contains(QStringLiteral("root-b")));
    }

    /// 来源栏只取“板目标 + 直接子目标”，板上的深层子目标按 id 单独取。
    void directChildSliceOnlyMaterializesTheNeededRows()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!writeGoals(dir).isEmpty());

        AppContext context;
        context.goalsPath = dir.filePath(QStringLiteral("goals.json"));
        context.dataPath = dir.path();
        GoalRepository repo(&context);

        const QVector<GoalRow> slice =
            repo.snapshot().goalWithDirectChildren(QStringLiteral("root-a"));
        QCOMPARE(slice.size(), 2);
        QCOMPARE(slice.at(0).id, QStringLiteral("root-a"));
        QCOMPARE(slice.at(0).depth, 0);
        QCOMPARE(slice.at(1).id, QStringLiteral("child-a"));
        QCOMPARE(slice.at(1).depth, 1);

        const QVector<GoalRow> picked = repo.snapshot().goalRowsFor(
            {QStringLiteral("root-b"), QStringLiteral("child-a")});
        QCOMPARE(picked.size(), 2);
        QSet<QString> ids;
        for (const GoalRow &row : picked) {
            ids.insert(row.id);
        }
        QVERIFY(ids.contains(QStringLiteral("root-b")));
        QVERIFY(ids.contains(QStringLiteral("child-a")));

        QVERIFY(repo.snapshot().goalRowsFor({}).isEmpty());
        QVERIFY(repo.snapshot().goalWithDirectChildren(QStringLiteral("ghost")).isEmpty());
    }

    /// 数据文件不存在时返回空（不能崩，也不能给出半截结果）。
    void missingFileYieldsEmpty()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppContext context;
        context.goalsPath = dir.filePath(QStringLiteral("不存在.json"));
        context.dataPath = dir.path();
        GoalRepository repo(&context);
        QVERIFY(repo.snapshot().flattenRows().isEmpty());
        QVERIFY(repo.snapshot().aliveIds().isEmpty());
    }

    /// 带内容指纹的读：同一代内容只解析一次；换内容后按新指纹重新解析（ADR-0151）。
    /// 无指纹的旧入口 `jiwei_goals_load` 仍总是重新解析，不受快照影响。
    void stampedLoadReusesOneParsePerGeneration()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeGoals(dir);
        QVERIFY(!path.isEmpty());
        const QByteArray pathBytes = path.toUtf8();

        jiwei_goals_snapshot_reset();
        const QByteArray firstStamp = stampOf(path).hash;
        QVERIFY(!firstStamp.isEmpty());

        {
            GoalsGuard first(jiwei_goals_load_stamped(pathBytes.constData(),
                                                      firstStamp.constData()));
            QVERIFY(!first.isNull());
            QCOMPARE(jiwei_goals_count(first.get()), 3);
        }
        {
            GoalsGuard second(jiwei_goals_load_stamped(pathBytes.constData(),
                                                       firstStamp.constData()));
            QVERIFY(!second.isNull());
        }
        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t entries = 0;
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(hits, uint64_t(1));
        QCOMPARE(misses, uint64_t(1));
        QVERIFY(entries >= uint64_t(1));

        // 内容变了：新指纹未命中 → 再解析一次。
        const QByteArray next = R"JSON([
  {"Id":"root-a","Title":"第一代","Children":[],"Timeline":[]}
])JSON";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(file.write(next), qint64(next.size()));
        file.close();
        const QByteArray nextStamp = stampOf(path).hash;
        QVERIFY(nextStamp != firstStamp);
        {
            GoalsGuard changed(jiwei_goals_load_stamped(pathBytes.constData(),
                                                        nextStamp.constData()));
            QVERIFY(!changed.isNull());
            QCOMPARE(jiwei_goals_count(changed.get()), 1);
        }
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(hits, uint64_t(1));
        QCOMPARE(misses, uint64_t(2));

        // 旧指纹（Watcher 还没追上的那一拍）不能命中成新一代：缓存按**算出来的**指纹存。
        {
            GoalsGuard stale(jiwei_goals_load_stamped(pathBytes.constData(),
                                                      firstStamp.constData()));
            QVERIFY(!stale.isNull());
            QCOMPARE(jiwei_goals_count(stale.get()), 1);
        }
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(hits, uint64_t(1));
        QCOMPARE(misses, uint64_t(3));

        // 无指纹入口仍总是重新解析，且不参与快照计数。
        {
            GoalsGuard uncached(jiwei_goals_load(pathBytes.constData()));
            QVERIFY(!uncached.isNull());
        }
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(hits, uint64_t(1));
        QCOMPARE(misses, uint64_t(3));

        jiwei_goals_snapshot_reset();
    }

    /// 写成功后按**写出的字节**发布：下一次带同一指纹的读直接命中，不再解析。
    void savePublishesTheWrittenBytesForTheNextStampedRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeGoals(dir);
        QVERIFY(!path.isEmpty());
        const QByteArray pathBytes = path.toUtf8();

        jiwei_goals_snapshot_reset();
        {
            GoalsGuard handle(jiwei_goals_load(pathBytes.constData()));
            QVERIFY(!handle.isNull());
            QCOMPARE(jiwei_goals_save(handle.get(), pathBytes.constData()), 1);
        }
        // 落盘后的真实字节 → 指纹：与 C++ `Watcher::contentStamp` 同一口径。
        const QByteArray writtenStamp = stampOf(path).hash;
        QVERIFY(!writtenStamp.isEmpty());
        {
            GoalsGuard reread(jiwei_goals_load_stamped(pathBytes.constData(),
                                                       writtenStamp.constData()));
            QVERIFY(!reread.isNull());
            QCOMPARE(jiwei_goals_count(reread.get()), 3);
        }
        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t entries = 0;
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(hits, uint64_t(1));
        QCOMPARE(misses, uint64_t(0));
        QVERIFY(entries >= uint64_t(1));

        jiwei_goals_snapshot_reset();
    }

    /// 时间线快照带稳定 id：旧数据没有 `Id` 时读入补 `legacy-`，第二次读同一条仍是它。
    /// 这是分析板活引用的 C++ 侧接缝（核心/FFI 各自还有一条）。
    void timelineSnapshotCarriesStableIds()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("goals.json"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"JSON([
  {
    "Id": "root-a", "Title": "写文档", "Timeline": [
      { "Timestamp": "2026-05-28T09:00:00+08:00", "Content": "旧记录", "Type": 1 }
    ]
  }
])JSON");
        file.close();

        AppContext context;
        context.goalsPath = path;
        context.dataPath = dir.path();
        GoalRepository repo(&context);

        const QVector<TimelineEntrySnapshot> first =
            repo.snapshot().timeline(QStringLiteral("root-a"));
        QCOMPARE(first.size(), 1);
        QCOMPARE(first.at(0).content, QStringLiteral("旧记录"));
        QVERIFY(!first.at(0).id.isEmpty());
        QVERIFY2(first.at(0).id.startsWith(QStringLiteral("legacy-")),
                 "旧条目应在读入时补确定性 legacy id");

        const QVector<TimelineEntrySnapshot> second =
            repo.snapshot().timeline(QStringLiteral("root-a"));
        QCOMPARE(second.size(), 1);
        QCOMPARE(second.at(0).id, first.at(0).id);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::GoalRowsBatchTest)

#include "GoalRowsBatchTest.moc"
