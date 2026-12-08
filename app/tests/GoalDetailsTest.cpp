// 详情窗值对象（`GoalDetails` / `GoalRepository::Snapshot::details()`）的测试。
//
// 此前 `GoalsPage::onOpenDetail()` 用 `field(goalId, 0..3)` 的魔数取四段文字，又整份
// `flattenRows()` 找类型/创建时间/两种时长，再把十个参数按位置传给对话框。这里钉住
// 收成一份值对象后的口径：
//   - 四个文本字段的顺序不变（0 标题 / 1 描述 / 2 过程分析 / 3 结果反馈）；
//   - 类型 / 创建时间 / 时长与同一份扁平行完全一致；
//   - 目标不存在（或 id 为空）交回空 optional，而不是一份全空的“假目标”。
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "appcontext.h"
#include "data/DataChange.h"
#include "data/GoalRepository.h"

using namespace jiwei;

namespace
{
/// 指向隔离数据目录：必须在第一次访问 Settings / AppContext **之前**设好
///（Settings 单例在首次取用时才读 %APPDATA%）。
bool isolateAppData(const QString &root)
{
    QDir().mkpath(root + QStringLiteral("/积微"));
    qputenv("APPDATA", root.toUtf8());
    return true;
}
} // namespace

class GoalDetailsTest : public QObject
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
        QFile::remove(m_context->goalsPath);
        QFile::remove(m_context->sessionsPath);
        m_context->watcher->rebase();
        m_context->syncGoalsStamp();
        bool ok = false;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            ok = edit.ensureGlobalGoal().success;
        });
        QVERIFY(ok);
    }

    /// 新加的目标：四个文本字段各归其位，类型/创建时间/时长与扁平行一致。
    void detailsCarryTheFourFieldsAndTheRowFacts()
    {
        QString goalId;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult added = edit.addRootGoal(QStringLiteral("详情标题"),
                                                         QStringLiteral("详情描述"), 2);
            QVERIFY(added.success);
            goalId = added.id;
        });
        QVERIFY(!goalId.isEmpty());
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            QVERIFY(edit.updateFields(goalId, QStringLiteral("详情标题"),
                                      QStringLiteral("详情描述"), QStringLiteral("过程分析正文"),
                                      QStringLiteral("结果反馈正文"), 2)
                        .success);
        });

        GoalRepository::Snapshot snapshot = m_context->goals->snapshot();
        QVERIFY(snapshot.isValid());
        const std::optional<GoalDetails> details = snapshot.details(goalId);
        QVERIFY(details.has_value());
        QCOMPARE(details->id, goalId);
        QCOMPARE(details->title, QStringLiteral("详情标题"));
        QCOMPARE(details->description, QStringLiteral("详情描述"));
        QCOMPARE(details->processAnalysis, QStringLiteral("过程分析正文"));
        QCOMPARE(details->resultFeedback, QStringLiteral("结果反馈正文"));
        QCOMPARE(details->goalType, 2);

        // 其余四项必须与同一份扁平行逐项一致（详情窗显示的就是列表里那一条的事实）。
        bool matched = false;
        for (const GoalRow &row : snapshot.flattenRows()) {
            if (row.id != goalId) {
                continue;
            }
            QCOMPARE(details->goalType, row.goalType);
            QCOMPARE(details->createdAtEpoch, row.createdAtEpoch);
            QCOMPARE(details->elapsedSeconds, row.elapsedSeconds);
            QCOMPARE(details->elapsedWithChildren, row.elapsedWithChildren);
            matched = true;
            break;
        }
        QVERIFY(matched);
    }

    /// 不存在 / 空 id：交回空，不编一份空目标。
    void missingGoalHasNoDetails()
    {
        GoalRepository::Snapshot snapshot = m_context->goals->snapshot();
        QVERIFY(snapshot.isValid());
        QVERIFY(!snapshot.details(QStringLiteral("no-such-goal")).has_value());
        QVERIFY(!snapshot.details(QString()).has_value());
    }

    /// 纯值默认：没填过的 `GoalDetails` 是“空目标”，不是某种隐式有效值。
    void goalDetailsDefaultsAreEmpty()
    {
        const GoalDetails details;
        QVERIFY(details.id.isEmpty());
        QVERIFY(details.title.isEmpty());
        QVERIFY(details.description.isEmpty());
        QVERIFY(details.processAnalysis.isEmpty());
        QVERIFY(details.resultFeedback.isEmpty());
        QCOMPARE(details.goalType, 0);
        QCOMPARE(details.createdAtEpoch, qint64(0));
        QCOMPARE(details.elapsedSeconds, 0);
        QCOMPARE(details.elapsedWithChildren, 0);
    }

private:
    QTemporaryDir *m_dir = nullptr;
    std::unique_ptr<AppContext> m_context;
};

QTEST_MAIN(GoalDetailsTest)
#include "GoalDetailsTest.moc"
