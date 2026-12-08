// 目标页写流程（`pages/GoalMutationFlow.h`）的单元测试。
//
// 用假 writer + 记录副作用回调，钉住三件事：
//   1. 写会话没打开（`opened == false`）→ 有一条可见失败、**不**刷新；
//   2. 核心拒绝（`opened && !success`）→ 同样只提示、不刷新、不产生任何后果；
//   3. 成功 → 动作特有的后果各一次，刷新恰好一次。
//
// 仓库本身的写语义在 `GoalsEditTest` 里，这里不重复；本测试只测“页面这一层怎么把
// 一次写翻成用户看得见的结果”。
#include "pages/GoalMutationFlow.h"

#include <QtTest>

#include <utility>

using namespace jiwei;

namespace
{

/// 一次流程用到的全部假端口与捕获。`flow()` 把引用绑进去。
struct Script
{
    QVector<GoalMutationRequest> requests;
    QVector<GoalMutationOutcome> replies;
    int writeIndex = 0;

    QVector<QString> failureTitles;
    QVector<QString> failureDetails;
    QVector<GoalStatusAction> sounds;
    QVector<QPair<QString, QString>> switches;
    QVector<QStringList> purges;
    QVector<QString> closedBoards;
    QVector<QString> removedBoardFiles;
    QVector<QString> closedDetails;
    QVector<QString> expanded;
    QVector<QString> collapsed;
    int titleInvalidations = 0;
    int refreshes = 0;

    GoalMutationPorts ports()
    {
        GoalMutationPorts p;
        p.write = [this](const GoalMutationRequest &request) {
            requests.append(request);
            if (writeIndex < replies.size()) {
                return replies.at(writeIndex++);
            }
            GoalMutationOutcome fallback;
            fallback.opened = true;
            fallback.success = true;
            return fallback;
        };
        p.invalidateGoalTitles = [this]() { ++titleInvalidations; };
        p.switchGoal = [this](const QString &from, const QString &to) {
            switches.append({from, to});
        };
        p.purgeGoalReferences = [this](const QStringList &ids) { purges.append(ids); };
        p.playStatusSound = [this](GoalStatusAction action) { sounds.append(action); };
        p.closeBoard = [this](const QString &goalId) { closedBoards.append(goalId); };
        p.removeBoardFile = [this](const QString &goalId) { removedBoardFiles.append(goalId); };
        p.closeDetail = [this](const QString &goalId) { closedDetails.append(goalId); };
        p.expand = [this](const QString &goalId) { expanded.append(goalId); };
        p.collapse = [this](const QString &goalId) { collapsed.append(goalId); };
        p.refresh = [this]() { ++refreshes; };
        p.reportFailure = [this](const QString &title, const QString &detail) {
            failureTitles.append(title);
            failureDetails.append(detail);
        };
        return p;
    }

    GoalMutationFlow flow() { return GoalMutationFlow(ports()); }
};

GoalMutationOutcome openedFailure(const QString &reason)
{
    GoalMutationOutcome outcome;
    outcome.opened = false;
    outcome.error = reason;
    return outcome;
}

GoalMutationOutcome rejected(const QString &reason)
{
    GoalMutationOutcome outcome;
    outcome.opened = true;
    outcome.success = false;
    outcome.error = reason;
    return outcome;
}

GoalMutationOutcome accepted()
{
    GoalMutationOutcome outcome;
    outcome.opened = true;
    outcome.success = true;
    return outcome;
}

} // namespace

class GoalMutationFlowTest : public QObject
{
    Q_OBJECT

private slots:
    /// 最核心的那条：`openForWrite()` 失败、body 没执行——页面必须说一句，且不要刷新。
    void openFailureIsVisibleAndDoesNotRefresh()
    {
        Script script;
        script.replies.append(openedFailure(QStringLiteral("磁盘被占用")));
        GoalMutationFlow flow = script.flow();

        const GoalMutationOutcome outcome = flow.addRootGoal(QStringLiteral("标题"), QString(), 1);

        QVERIFY(!outcome.opened);
        QVERIFY(!outcome.success);
        QVERIFY(!outcome.written());
        QCOMPARE(script.requests.size(), 1);
        QCOMPARE(script.requests.first().action, GoalMutationAction::AddRootGoal);
        QCOMPARE(script.requests.first().title, QStringLiteral("标题"));
        QCOMPARE(script.requests.first().goalType, 1);
        // 只提示一次，正文就是 writer 给的人话原因
        QCOMPARE(script.failureTitles, QVector<QString>{QStringLiteral("添加目标失败")});
        QCOMPARE(script.failureDetails, QVector<QString>{QStringLiteral("磁盘被占用")});
        // 界面上的数据没变：不刷新
        QCOMPARE(script.refreshes, 0);
    }

    /// writer 没给原因时用统一那句；仍然只提示一次。
    void openFailureFallsBackToTheHumanReason()
    {
        Script script;
        script.replies.append(openedFailure(QString()));
        GoalMutationFlow flow = script.flow();

        flow.removeSubtree(QStringLiteral("g1"));

        QCOMPARE(script.failureTitles, QVector<QString>{QStringLiteral("删除失败")});
        QCOMPARE(script.failureDetails, QVector<QString>{goalMutationOpenFailureReason()});
        QCOMPARE(script.refreshes, 0);
    }

    /// 核心拒绝：写会话打开了，但这次写没生效。同样不刷新，也不做任何写后后果。
    void coreRejectionIsVisibleAndDoesNotRefresh()
    {
        Script script;
        script.replies.append(rejected(QStringLiteral("目标不存在")));
        GoalMutationFlow flow = script.flow();

        const GoalMutationOutcome outcome = flow.changeStatus(QStringLiteral("g1"),
                                                              GoalStatusAction::Fail);

        QVERIFY(outcome.opened);
        QVERIFY(!outcome.success);
        QCOMPARE(script.failureTitles, QVector<QString>{QStringLiteral("状态没能更新")});
        QCOMPARE(script.failureDetails, QVector<QString>{QStringLiteral("目标不存在")});
        QVERIFY(script.sounds.isEmpty());
        QCOMPARE(script.refreshes, 0);
    }

    /// 删除失败时尤其不能清引用 / 关板窗：数据还在，板也该还在。
    void failedRemoveLeavesBoardsAndSessionsAlone()
    {
        Script script;
        script.replies.append(rejected(QStringLiteral("删不掉")));
        GoalMutationFlow flow = script.flow();

        flow.removeSubtree(QStringLiteral("g1"));

        QVERIFY(script.purges.isEmpty());
        QVERIFY(script.closedBoards.isEmpty());
        QVERIFY(script.removedBoardFiles.isEmpty());
        QVERIFY(script.closedDetails.isEmpty());
        QVERIFY(script.collapsed.isEmpty());
        QCOMPARE(script.refreshes, 0);
    }

    void successRefreshesExactlyOnce()
    {
        Script script;
        script.replies.append(accepted());
        GoalMutationFlow flow = script.flow();

        const GoalMutationOutcome outcome = flow.addRootGoal(QStringLiteral("标题"), QString(), 1);

        QVERIFY(outcome.written());
        QCOMPARE(script.refreshes, 1);
    }

    /// 改状态：只在成功时按**这一次的动作号**响一次。
    void changeStatusPlaysSoundOnlyOnSuccess()
    {
        Script script;
        script.replies.append(accepted());
        GoalMutationFlow flow = script.flow();
        flow.changeStatus(QStringLiteral("g1"), GoalStatusAction::Fail);

        QCOMPARE(script.sounds, QVector<GoalStatusAction>{GoalStatusAction::Fail});
        QCOMPARE(script.refreshes, 1);
    }

    /// 「完成一次」走完成槽（不是它自己的动作号，ADR-0019 第 1 节）。
    void recurringOncePlaysTheCompleteSlot()
    {
        Script script;
        GoalMutationOutcome reply = accepted();
        reply.quantity = 3;
        script.replies.append(reply);
        GoalMutationFlow flow = script.flow();

        const GoalMutationOutcome outcome = flow.recurringOnce(QStringLiteral("g1"));

        QCOMPARE(outcome.quantity, 3);
        QCOMPARE(script.sounds, QVector<GoalStatusAction>{GoalStatusAction::Complete});
        QCOMPARE(script.refreshes, 1);
    }

    /// 加子目标：展开父卡（各一次）→ 当前目标恰是父目标的那一侧切到新子目标 → 刷新一次。
    void addSubgoalExpandsSwitchesAndRefreshesOnce()
    {
        Script script;
        GoalMutationOutcome reply = accepted();
        reply.id = QStringLiteral("child");
        script.replies.append(reply);
        GoalMutationFlow flow = script.flow();

        const GoalMutationOutcome outcome =
            flow.addSubgoal(QStringLiteral("parent"), QStringLiteral("子"), QString(), 1);

        QCOMPARE(outcome.id, QStringLiteral("child"));
        QCOMPARE(script.expanded, QVector<QString>{QStringLiteral("parent")});
        QCOMPARE(script.switches.size(), 1);
        QCOMPARE(script.switches.first().first, QStringLiteral("parent"));
        QCOMPARE(script.switches.first().second, QStringLiteral("child"));
        QCOMPARE(script.refreshes, 1);
    }

    /// 成功但核心没交回 id（理论上的边界）：不把计时器目标切成空串。
    void addSubgoalWithoutIdDoesNotSwitchToEmpty()
    {
        Script script;
        script.replies.append(accepted());
        GoalMutationFlow flow = script.flow();

        flow.addSubgoal(QStringLiteral("parent"), QStringLiteral("子"), QString(), 1);

        QVERIFY(script.switches.isEmpty());
        QCOMPARE(script.expanded, QVector<QString>{QStringLiteral("parent")});
    }

    /// 删除：被删子树的引用清一次、每块板关窗 + 删文件各一次、收起被删卡、刷新一次。
    void removePurgesReferencesAndBoardFilesOncePerRemovedId()
    {
        Script script;
        GoalMutationOutcome reply = accepted();
        reply.removedIds = {QStringLiteral("g1"), QStringLiteral("g1-child")};
        script.replies.append(reply);
        GoalMutationFlow flow = script.flow();

        flow.removeSubtree(QStringLiteral("g1"));

        QCOMPARE(script.purges.size(), 1);
        QCOMPARE(script.purges.first(),
                 QStringList({QStringLiteral("g1"), QStringLiteral("g1-child")}));
        QCOMPARE(script.closedBoards,
                 QVector<QString>({QStringLiteral("g1"), QStringLiteral("g1-child")}));
        QCOMPARE(script.removedBoardFiles,
                 QVector<QString>({QStringLiteral("g1"), QStringLiteral("g1-child")}));
        QCOMPARE(script.closedDetails,
                 QVector<QString>({QStringLiteral("g1"), QStringLiteral("g1-child")}));
        QCOMPARE(script.collapsed, QVector<QString>{QStringLiteral("g1")});
        QCOMPARE(script.refreshes, 1);
    }

    /// 改名保存：标题失效一次、刷新一次；请求里带的是详情窗算出的脏字段掩码。
    void saveDetailsInvalidatesTitlesOnce()
    {
        Script script;
        script.replies.append(accepted());
        GoalMutationFlow flow = script.flow();

        const quint32 mask = goalFieldBit(GoalField::Title) | goalFieldBit(GoalField::GoalType);
        flow.saveDetails(QStringLiteral("g1"), QStringLiteral("新标题"), QStringLiteral("描述"),
                         QStringLiteral("过程"), QStringLiteral("结果"), 2, mask);

        QCOMPARE(script.requests.size(), 1);
        QCOMPARE(script.requests.first().action, GoalMutationAction::SaveDetails);
        QCOMPARE(script.requests.first().goalType, 2);
        QCOMPARE(script.requests.first().changedMask, mask);
        QCOMPARE(script.titleInvalidations, 1);
        QCOMPARE(script.refreshes, 1);
    }

    /// 失败时既不刷新、也不做改名后果：详情窗据此保留草稿（`written()` 为 false）。
    void saveDetailsFailureDoesNotInvalidateOrRefresh()
    {
        Script script;
        script.replies.append(rejected(QStringLiteral("目标不存在")));
        GoalMutationFlow flow = script.flow();

        const GoalMutationOutcome outcome =
            flow.saveDetails(QStringLiteral("g1"), QStringLiteral("新标题"), QString(), QString(),
                             QString(), 1, goalFieldBit(GoalField::Title));

        QVERIFY(outcome.opened);
        QVERIFY(!outcome.written());
        QCOMPARE(script.failureTitles, QVector<QString>{QStringLiteral("保存失败")});
        QCOMPARE(script.failureDetails, QVector<QString>{QStringLiteral("目标不存在")});
        QCOMPARE(script.titleInvalidations, 0);
        QCOMPARE(script.refreshes, 0);
    }

    /// 改父目标：展开新父一次；置顶没有新父可展开，只刷新。
    void setParentExpandsNewParentAndTopLevelDoesNot()
    {
        Script script;
        script.replies.append(accepted());
        script.replies.append(accepted());
        GoalMutationFlow flow = script.flow();

        flow.setParent(QStringLiteral("g1"), QStringLiteral("new-parent"));
        QCOMPARE(script.expanded, QVector<QString>{QStringLiteral("new-parent")});
        QCOMPARE(script.refreshes, 1);

        flow.setTopLevel(QStringLiteral("g1"));
        QCOMPARE(script.expanded, QVector<QString>{QStringLiteral("new-parent")});
        QCOMPARE(script.refreshes, 2);
    }

    /// 没有 writer（装配漏了）也不能静默：按“写会话打不开”提示一次。
    void missingWriterIsVisible()
    {
        GoalMutationPorts ports;
        int failures = 0;
        ports.reportFailure = [&failures](const QString &, const QString &) { ++failures; };
        GoalMutationFlow flow(std::move(ports));

        const GoalMutationOutcome outcome = flow.setTopLevel(QStringLiteral("g1"));

        QVERIFY(!outcome.opened);
        QCOMPARE(failures, 1);
    }
};

QTEST_APPLESS_MAIN(GoalMutationFlowTest)
#include "GoalMutationFlowTest.moc"
