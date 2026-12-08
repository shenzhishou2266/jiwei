// 会话控制器：一种计时器（番茄钟或计时器）的会话编排 —— 目标选择、互斥裁定、
// 记录协议（take 事件 → record_session → 清注册表运行标记）。这里页面与
// 小组件共用的 FocusSessionService / TimerService 单例角色：此前该角色被拆散在
// 裸 FFI 句柄、Rust 注册表与 MainWindow 的信号布线里，三个视图各持目标副本逐秒
// 轮询对齐（同一套编排抄了三份）。
//
// goalId 的单一事实源在本对象；互斥注册表（Rust 全局锁）降级为写透的观测面——
// 探针回读与外部工具仍可看。
//
// **它不再是 QObject**：曾经有一个 `goalChanged()` 信号，注释说"视图经它跟上"，但
// 全仓没有任何订阅方（视图跟的是 `SessionRegistry::ticked/stateChanged`）——死信号 +
// 误导性注释。删掉之后这个类只做编排，通知统一由注册表发。
#pragma once

#include <QString>
#include <QStringList>

#include <functional>

#include "session/SessionPorts.h"
#include "session/TimerKind.h"

namespace jiwei
{

struct TimerHandles;

class SessionController
{
public:
    /// 只收"计时句柄 + 四个动作"：目标读写、会话落盘、提示音、时钟重判。
    /// 生产装配见 `session/SessionAdapters.*`；测试用假实现（架构审查 06）。
    SessionController(TimerKind kind, TimerHandles &handles, SessionPorts ports);

    TimerKind kind() const { return m_kind; }

    // ---- 目标（单一事实源）----

    /// 当前目标 id；无目标时为全局目标哨兵（global-goal）。
    QString goalId() const { return m_goalId; }
    /// 当前目标标题（选定时缓存；目标被改名后经 GoalsPage → invalidateGoalTitles 刷新）。
    QString goalTitle() const { return m_goalTitle; }
    /// 选择目标语义：先停计时，倒计时重置、秒表从（新）目标累计时长起步。
    /// 计时器侧：同一目标且未在计时不做任何事（early-return）。
    /// **秒表真正换目标时先把旧目标这一段结算成一条会话**（运行中/暂停中都算），
    /// 再换目标、按新目标累计时长重新起步；同一目标与倒计时/番茄钟仍走原语义。
    void selectGoal(const QString &goalId);
    /// 仅换目标、**不停表**（`小组件` 直接赋 `当前目标` 而**不**调
    /// `停止计时`）。小组件的目标选择已统一走 `selectGoal`；这条现在留给番茄钟页的
    /// "清空当前目标"（只换目标、不动计时）与调试探针。
    ///
    /// "不停表"不等于"不初始化"：把"秒表按新目标累计时长起步"做在
    /// `计时服务` 的当前目标赋值入口里，所以这条路径同样要在**计时器未运行时**
    /// 把起步值补上，否则选了目标却显示不出累计时长。倒计时模式不重置
    /// （赋值入口也不重置，重置只在 `selectGoal` 里）。
    void setGoalId(const QString &goalId);
    /// 用户可见的"加子目标后切到新子目标"（`GoalsPage::switchGoal`）：与 `setGoalId`
    /// 的差别只在切完之后——**保留切换前的运行/暂停状态**，不把秒表停在原地。
    ///
    /// 秒表真换目标时按 ADR-0166 的同一套顺序：先结算旧目标这一段（运行中与暂停中都算），
    /// 再写新目标、按新目标累计时长 seed；切之前在跑就继续跑，暂停中就保持暂停；
    /// 空闲时只 seed。倒计时/番茄钟仍走 `setGoalId` 的"只换目标、不动计时"语义。
    /// 结算失败的提示与 `stopAndRecord` 走同一条窄回调（ADR-0167）。
    void switchGoalPreservingTimerState(const QString &goalId);
    /// 清空目标：停计时、重置、回到全局目标。
    /// 秒表运行/暂停中清空时先把旧目标这一段结算掉，再切到全局目标并复位（ADR-0167）。
    void clearGoal();
    /// 在当前目标下添加子目标（无目标时加为根目标），并切到新目标（SelectGoal 语义）。
    /// 按钮回调与调试钩子共用这一段，保证测的就是真实流程。
    /// 失败返回空串，原因见 `lastGoalError()`。
    QString addGoalRelativeToCurrent(const QString &title, const QString &description, int type);
    /// 最近一次"添加目标"失败的原因（成功或还没调用过时为空串）。
    /// 此前这里静默返回空串、页面也不看返回值——写入失败在界面上没有任何痕迹。
    QString lastGoalError() const { return m_lastGoalError; }
    /// 秒表起步秒数：当前目标的累计时长（全局目标/无目标 → 0）。
    int goalSeedSeconds() const;
    /// 目标被删除后清引用（目标页删除流调用）；命中当前目标时回到全局目标。
    void purgeGoalReferences(const QStringList &removedIds);

    // ---- 计时控制（互斥裁定 + 注册表运行标记同步）----

    /// 播放/暂停。若另一计时器正在为同一目标计时则拒绝：返回提示文案且状态不变；
    /// 否则切换句柄状态、同步注册表运行标记并返回空串。只在"开始"方向检查互斥。
    QString togglePlayPause();
    /// 每秒推进：驱动句柄 tick；自然完成时记录会话（含提示音）并清运行标记。
    void tick();
    /// 手动停止：取停止事件，有可记时长才记录（倒计时文案"完成了一次倒计时"），
    /// 然后清运行标记。
    void stopAndRecord();
    /// 会话写入失败的回调（窄接缝）：控制器不是 QObject，失败只交回这一条。
    /// 生产装配在 `MainWindow`（一次失败提示一次，成功不提示）；测试/探针不设也不影响
    /// 既有记录行为（`MainWindow` 装配见 ADR-0167）。
    void setSessionWriteFailureHandler(std::function<void(const QString &)> handler)
    {
        m_sessionWriteFailure = handler;
    }

    // ---- 互斥判定要读的自身状态（注册表把它转给纯函数口径）----

    /// 句柄当前是否在跑。
    bool isHandleActive() const;
    /// 当前目标是不是全局目标哨兵（空 id 也算）。
    bool isGlobalGoal() const;

    // ---- 调试探针（保持既有 CLI 探针的链路与输出）----
    /// 模拟"另一处改了目标"（不动计时；--debug-widget-mode-sync 用）。
    void debugSetGoalId(const QString &goalId) { setGoalIdInternal(goalId); }
    /// 把句柄的运行状态刷进探针记录（探针在句柄层操作后调用）。
    void debugSyncActiveState() { syncActiveState(); }
    /// 最近一次控制动作的效果记录（探针用；注册表回读的替代）。
    QString lastEffect() const { return m_lastEffect; }
    /// 自然完成过几次（探针用）：`tick()` 里走到"响提示音 + 记录"的那条分支。
    /// 时钟改为按需启停后，这条计数用来证明"最后一次推进仍然发生在完成那一拍"。
    int naturalCompletions() const { return m_naturalCompletions; }

private:
    /// 只允许 `SessionRegistry` 调：注册表负责给两个控制器互设对侧。
    friend class SessionRegistry;
    void setOther(SessionController *other) { m_other = other; }
    /// 只在"开始/暂停/停止/切目标/重置"这类动作末尾调；`tick` 由注册表统一收尾。
    void afterActivityMutation();
    void setGoalIdInternal(const QString &goalId);
    void refreshTitle();
    void syncActiveState();
    void recordProbeEffect(const QString &text) { m_lastEffect = text; }
    void resetHandle();
    /// 秒表"这一段"的唯一结算点：取走实际时长并停表，按 `stopAndRecord` 的同一种
    /// 类型/文案写一条记录。返回是否真的写了（`elapsed > 0`）。
    bool settleStopwatchSegment();
    void recordSession(int elapsedSeconds, int timerType, bool isStopRecord);
    QString conflictMessage() const;

    TimerKind m_kind;
    TimerHandles &m_handles;
    SessionPorts m_ports;
    SessionController *m_other = nullptr;
    QString m_goalId;
    QString m_goalTitle;
    QString m_lastGoalError; // 最近一次 addGoalRelativeToCurrent 的失败原因
    QString m_lastEffect; // 探针：最近一次动作效果（原注册表回读的位置）
    int m_naturalCompletions = 0; // 探针：自然完成次数
    std::function<void(const QString &)> m_sessionWriteFailure; // 空 = 不提示（测试/探针）
};

} // namespace jiwei
