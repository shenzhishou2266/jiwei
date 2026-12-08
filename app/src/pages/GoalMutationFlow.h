// 目标页的八个写入口收成一条流程：打开写会话 → 失败可见 → 写后后果 → 统一刷新一次。
//
// 此前的问题（架构审查 06 的同一类毛病，只是换了一个页面）：
//   1. `GoalRepository::edit(body)` 在 `openForWrite()` 失败时直接返回 false，body **不执行**；
//      八个调用点都把那个 bool 丢了，于是界面一个字都不说，还照常 `refresh()` 假装成功。
//   2. 写成功后的后果按槽各抄一遍（提示音 / 标题失效 / 计时器切目标 / 清引用 / 关板窗 +
//      删板文件 / 展开 / 刷新），没有人说得清完整清单，加一个动作就要再猜一次。
//   3. 失败提示散在调用点里，每个动作自己决定兜底文案。
//
// 这一层只认**值与回调**（与 `pages/AlarmEditFlow.h` 同一条做法）：不建 QWidget、不碰
// GoalRepository / AppContext / FFI。生产端的 `RepositoryGoalWriter`
// （`pages/GoalWriteAdapter.h`）把请求翻成一次 `GoalRepository::edit()`；测试用假 writer
// 直接模拟“句柄没拿到”和“核心拒绝”两种失败。页面的其余副作用（声音 / 会话 / 板窗 /
// 展开态 / 刷新 / 提示）都经 `GoalMutationPorts` 递进来。
//
// 失败语义是刻意分开的：
//   * `opened == false` —— 写会话没打开，body 没执行：提示一次，**不刷新**（界面没变）；
//   * `opened && !success` —— 核心拒绝了这次写：提示一次，**不刷新**；
//   * 成功 —— 先执行动作特有的后果，再刷新**恰好一次**。
#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <functional>
#include <utility>

#include "data/GoalFields.h"
#include "data/GoalStatusAction.h"

namespace jiwei
{

/// 八个写入口各对应一个动作；后果表按它分派（`GoalMutationFlow::applyConsequences`）。
enum class GoalMutationAction
{
    AddRootGoal,
    ChangeStatus,
    RecurringOnce,
    AddSubgoal,
    RemoveSubtree,
    SetTopLevel,
    SetParent,
    SaveDetails,
};

/// 一次写请求。字段按动作取用（与 `GoalRepository::Edit` 的入口一一对应）：
///   AddRootGoal   title / description / goalType
///   AddSubgoal    goalId（父目标）/ title / description / goalType
///   ChangeStatus  goalId / statusAction
///   RecurringOnce goalId
///   RemoveSubtree goalId
///   SetTopLevel   goalId
///   SetParent     goalId / newParentId
///   SaveDetails   goalId / title / description / processAnalysis / resultFeedback /
///                 goalType / changedMask（只写置位字段，ADR-0164）
struct GoalMutationRequest
{
    GoalMutationAction action = GoalMutationAction::AddRootGoal;
    QString goalId;
    QString title;
    QString description;
    QString processAnalysis;
    QString resultFeedback;
    QString newParentId;
    int goalType = 0;
    /// 只有 SaveDetails 用：详情窗改过的字段位（见 `data/GoalFields.h`）。
    /// 默认 0 = 一个字段都不写；生产端由 `goalDetailForm` 算出，别的动作不看它。
    quint32 changedMask = 0;
    GoalStatusAction statusAction = GoalStatusAction::Complete;
};

/// 写会话交回的结果。
///
/// `opened` 默认 false：假 writer 如果只填了 `success` 而忘了 `opened`，流程会按“句柄没
/// 拿到”处理——宁可多报一次失败，也不把没发生的写当成成功。
struct GoalMutationOutcome
{
    bool opened = false;
    bool success = false;
    QString error;
    /// 新建目标回 id（AddRootGoal / AddSubgoal）。
    QString id;
    /// 删除回被删子树全部 id（RemoveSubtree）。
    QStringList removedIds;
    /// 重复目标“完成一次”回新的完成次数。
    int quantity = 0;

    bool written() const { return opened && success; }
    explicit operator bool() const { return written(); }
};

/// 页面递进来的六个副作用接缝。对应**真实会发生的事**，没有一件是抽象出来的：
///   write                一次写会话（生产 = RepositoryGoalWriter，测试 = 假 writer）
///   invalidateGoalTitles 目标被改名 → 两侧计时器缓存标题失效
///   switchGoal           加子目标时，正指着父目标的计时器切到新子目标
///   purgeGoalReferences  删目标时清掉计时器里对被删 id 的引用
///   playStatusSound      状态音（动作号决定响哪个槽）
///   closeBoard/removeBoardFile  目标没了，板窗丢弃未保存内容、板文件删除
///   closeDetail          目标被删，已开的详情窗关闭（不再编辑一个不存在的目标）
///   expand/collapse      新建子目标 / 挂靠后展开新父、删除后收起被删卡
///   refresh              页面重建一次（只有成功才会被调用）
///   reportFailure        唯一一处“这次写没成”的提示
///
/// 空回调一律跳过：测试只装它关心的那几个。
struct GoalMutationPorts
{
    std::function<GoalMutationOutcome(const GoalMutationRequest &)> write;
    std::function<void()> invalidateGoalTitles;
    std::function<void(const QString &fromGoalId, const QString &toGoalId)> switchGoal;
    std::function<void(const QStringList &removedIds)> purgeGoalReferences;
    std::function<void(GoalStatusAction action)> playStatusSound;
    std::function<void(const QString &goalId)> closeBoard;
    std::function<void(const QString &goalId)> removeBoardFile;
    std::function<void(const QString &goalId)> closeDetail;
    std::function<void(const QString &goalId)> expand;
    std::function<void(const QString &goalId)> collapse;
    std::function<void()> refresh;
    std::function<void(const QString &title, const QString &detail)> reportFailure;
};

/// 失败提示的标题（与旧调用点逐字一致，探针/截图不必重新对文案）。
inline QString goalMutationFailureTitle(GoalMutationAction action)
{
    switch (action) {
    case GoalMutationAction::AddRootGoal: return QStringLiteral("添加目标失败");
    case GoalMutationAction::ChangeStatus: return QStringLiteral("状态没能更新");
    case GoalMutationAction::RecurringOnce: return QStringLiteral("完成一次失败");
    case GoalMutationAction::AddSubgoal: return QStringLiteral("添加子目标失败");
    case GoalMutationAction::RemoveSubtree: return QStringLiteral("删除失败");
    case GoalMutationAction::SetTopLevel: return QStringLiteral("置顶失败");
    case GoalMutationAction::SetParent: return QStringLiteral("修改父目标失败");
    case GoalMutationAction::SaveDetails: return QStringLiteral("保存失败");
    }
    return QStringLiteral("操作失败");
}

/// 写会话没打开时给用户的那句话（不是核心错误，核心根本没被调用）。
inline QString goalMutationOpenFailureReason()
{
    return QStringLiteral("没能打开目标数据，这次操作没有执行。请稍后再试。");
}

class GoalMutationFlow
{
public:
    explicit GoalMutationFlow(GoalMutationPorts ports) : m_ports(std::move(ports)) {}

    GoalMutationOutcome addRootGoal(const QString &title, const QString &description, int type);
    GoalMutationOutcome changeStatus(const QString &goalId, GoalStatusAction action);
    GoalMutationOutcome recurringOnce(const QString &goalId);
    GoalMutationOutcome addSubgoal(const QString &parentGoalId, const QString &title,
                                   const QString &description, int type);
    GoalMutationOutcome removeSubtree(const QString &goalId);
    GoalMutationOutcome setTopLevel(const QString &goalId);
    GoalMutationOutcome setParent(const QString &goalId, const QString &newParentId);
    GoalMutationOutcome saveDetails(const QString &goalId, const QString &title,
                                    const QString &description, const QString &processAnalysis,
                                    const QString &resultFeedback, int type, quint32 changedMask);

    /// 八个动作的唯一出口：成败分支、后果表、刷新都在这里，不给调用点抄第二遍。
    GoalMutationOutcome run(const GoalMutationRequest &request);

private:
    void applyConsequences(const GoalMutationRequest &request,
                           const GoalMutationOutcome &outcome) const;
    void reportFailure(const QString &title, const QString &detail) const;

    GoalMutationPorts m_ports;
};

inline GoalMutationOutcome GoalMutationFlow::addRootGoal(const QString &title,
                                                         const QString &description, int type)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::AddRootGoal;
    request.title = title;
    request.description = description;
    request.goalType = type;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::changeStatus(const QString &goalId,
                                                          GoalStatusAction action)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::ChangeStatus;
    request.goalId = goalId;
    request.statusAction = action;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::recurringOnce(const QString &goalId)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::RecurringOnce;
    request.goalId = goalId;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::addSubgoal(const QString &parentGoalId,
                                                        const QString &title,
                                                        const QString &description, int type)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::AddSubgoal;
    request.goalId = parentGoalId;
    request.title = title;
    request.description = description;
    request.goalType = type;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::removeSubtree(const QString &goalId)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::RemoveSubtree;
    request.goalId = goalId;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::setTopLevel(const QString &goalId)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::SetTopLevel;
    request.goalId = goalId;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::setParent(const QString &goalId,
                                                       const QString &newParentId)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::SetParent;
    request.goalId = goalId;
    request.newParentId = newParentId;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::saveDetails(const QString &goalId,
                                                         const QString &title,
                                                         const QString &description,
                                                         const QString &processAnalysis,
                                                         const QString &resultFeedback, int type,
                                                         quint32 changedMask)
{
    GoalMutationRequest request;
    request.action = GoalMutationAction::SaveDetails;
    request.goalId = goalId;
    request.title = title;
    request.description = description;
    request.processAnalysis = processAnalysis;
    request.resultFeedback = resultFeedback;
    request.goalType = type;
    request.changedMask = changedMask;
    return run(request);
}

inline GoalMutationOutcome GoalMutationFlow::run(const GoalMutationRequest &request)
{
    GoalMutationOutcome outcome;
    if (!m_ports.write) {
        outcome.opened = false;
        outcome.error = goalMutationOpenFailureReason();
        reportFailure(goalMutationFailureTitle(request.action), outcome.error);
        return outcome;
    }

    outcome = m_ports.write(request);
    const QString title = goalMutationFailureTitle(request.action);
    if (!outcome.opened) {
        // 句柄没拿到：body 没执行，数据没变——提示一次，绝不刷新。
        reportFailure(title, outcome.error.isEmpty() ? goalMutationOpenFailureReason()
                                                     : outcome.error);
        return outcome;
    }
    if (!outcome.success) {
        // 核心拒绝：同样不刷新（界面上的数据本来就是写前那份）。
        reportFailure(title, outcome.error);
        return outcome;
    }

    applyConsequences(request, outcome);
    if (m_ports.refresh) {
        m_ports.refresh();
    }
    return outcome;
}

inline void GoalMutationFlow::applyConsequences(const GoalMutationRequest &request,
                                                const GoalMutationOutcome &outcome) const
{
    // 动作特有的后果；成功分支的公共部分（刷新一次）在 run() 里。
    switch (request.action) {
    case GoalMutationAction::AddRootGoal:
    case GoalMutationAction::SetTopLevel:
        break;
    case GoalMutationAction::ChangeStatus:
        if (m_ports.playStatusSound) {
            m_ports.playStatusSound(request.statusAction);
        }
        break;
    case GoalMutationAction::RecurringOnce:
        // “完成一次”与“完成”共用完成槽（ADR-0019 第 1 节）。
        if (m_ports.playStatusSound) {
            m_ports.playStatusSound(GoalStatusAction::Complete);
        }
        break;
    case GoalMutationAction::AddSubgoal:
        if (m_ports.expand) {
            m_ports.expand(request.goalId);
        }
        // 父目标正是计时器/番茄钟的当前目标时，切到新子目标（空 id 不切）。
        if (!outcome.id.isEmpty() && m_ports.switchGoal) {
            m_ports.switchGoal(request.goalId, outcome.id);
        }
        break;
    case GoalMutationAction::RemoveSubtree:
        if (!outcome.removedIds.isEmpty() && m_ports.purgeGoalReferences) {
            m_ports.purgeGoalReferences(outcome.removedIds);
        }
        for (const QString &removedId : outcome.removedIds) {
            if (m_ports.closeBoard) {
                m_ports.closeBoard(removedId);
            }
            if (m_ports.removeBoardFile) {
                m_ports.removeBoardFile(removedId);
            }
            // 已开的详情窗不能继续编辑一个不存在的目标（ADR-0164）。
            if (m_ports.closeDetail) {
                m_ports.closeDetail(removedId);
            }
        }
        if (m_ports.collapse) {
            m_ports.collapse(request.goalId);
        }
        break;
    case GoalMutationAction::SetParent:
        // 置顶（空父）没有“新父”可展开；那一条走 SetTopLevel。
        if (!request.newParentId.isEmpty() && m_ports.expand) {
            m_ports.expand(request.newParentId);
        }
        break;
    case GoalMutationAction::SaveDetails:
        // 标题可能被改：刷新两侧计时器的缓存标题（视图下一次刷新时读到新标题）。
        if (m_ports.invalidateGoalTitles) {
            m_ports.invalidateGoalTitles();
        }
        break;
    }
}

inline void GoalMutationFlow::reportFailure(const QString &title, const QString &detail) const
{
    if (!m_ports.reportFailure) {
        return;
    }
    m_ports.reportFailure(title, detail.isEmpty() ? QStringLiteral("操作没有生效，请稍后重试。")
                                                  : detail);
}

} // namespace jiwei
