#include "session/SessionController.h"

#include "session/SessionConflict.h"
#include "session/TimerHandles.h"

namespace jiwei
{

SessionController::SessionController(TimerKind kind, TimerHandles &handles, SessionPorts ports)
    : m_kind(kind)
    , m_handles(handles)
    , m_ports(ports)
{
    // 初始目标为全局目标（控件构造时当前目标 = 全局目标）
    setGoalIdInternal(QStringLiteral("global-goal"));
}

bool SessionController::isGlobalGoal() const
{
    return m_goalId.isEmpty() || m_goalId == QStringLiteral("global-goal");
}

bool SessionController::isHandleActive() const
{
    return m_kind == TimerKind::Pomodoro
        ? jiwei_pomodoro_is_active(m_handles.pomodoro) != 0
        : jiwei_timer_is_active(m_handles.timer) != 0;
}

void SessionController::resetHandle()
{
    if (m_kind == TimerKind::Pomodoro) {
        jiwei_pomodoro_reset(m_handles.pomodoro);
    } else {
        jiwei_timer_reset(m_handles.timer);
    }
}

void SessionController::syncActiveState()
{
    // 运行标记消费方已全部迁到本控制器（互斥读兄弟状态、探针读 m_lastEffect）；
    // Rust 侧互斥注册表已删除，这里只需刷新探针记录。
    recordProbeEffect(QStringLiteral("active=%1").arg(isHandleActive() ? 1 : 0));
}

void SessionController::afterActivityMutation()
{
    m_ports.clock.activityChanged();
}

void SessionController::setGoalIdInternal(const QString &goalId)
{
    m_goalId = goalId;
    m_goalTitle = isGlobalGoal() ? QString() : m_ports.goals.title(goalId);
}

bool SessionController::settleStopwatchSegment()
{
    // 与 `stopAndRecord` 同一种记录：秒表 isStopRecord=true，倒计时=false。
    // 调用点只负责"什么时候结算"；取时长、停表、类型与文案都在这一处，避免
    // selectGoal / clearGoal / switchGoalPreservingTimerState 各抄一份。
    int timerType = 0;
    const int elapsed = jiwei_timer_take_stop_elapsed(m_handles.timer, &timerType);
    if (elapsed <= 0) {
        return false;
    }
    recordSession(elapsed, timerType, timerType != 3);
    return true;
}

void SessionController::refreshTitle()
{
    const QString title = isGlobalGoal() ? QString() : m_ports.goals.title(m_goalId);
    if (title != m_goalTitle) {
        m_goalTitle = title;
        }
}

void SessionController::selectGoal(const QString &goalId)
{
    if (m_kind == TimerKind::Timer) {
        // early-return：同一目标且计时器未运行 → 不做任何事
        if (goalId == m_goalId && !isHandleActive()) {
            return;
        }
        const bool goalChanged = goalId != m_goalId;
        const bool stopwatch = jiwei_timer_is_stopwatch(m_handles.timer);
        if (goalChanged && stopwatch) {
            // 秒表换目标：先把旧目标这一段结算掉，再换目标重新起步。
            // 运行中与暂停中都走这里——tick 推进的只是显示，经过的时间只有在
            // `take_stop_elapsed` 里才变成"这一段的实际时长"。必须在
            // `setGoalIdInternal` 之前取，记录才会落到旧目标的 m_goalId 上。
            // take 同时清掉 session_started，因此下一段从新目标的累计时长起步。
            settleStopwatchSegment();
            setGoalIdInternal(goalId);
            syncActiveState();
            jiwei_timer_seed_from_seconds(m_handles.timer, goalSeedSeconds());
        } else {
            // 同一目标、或倒计时模式：保持原有语义（同目标不停表；倒计时换目标重置）。
            setGoalIdInternal(goalId);
            // 先停止计时器（停止计时 → 当前目标 setter）
            if (jiwei_timer_is_active(m_handles.timer)) {
                jiwei_timer_toggle_play_pause(m_handles.timer);
            }
            syncActiveState();
            if (!stopwatch) {
                // 倒计时模式切换目标时重置计时
                jiwei_timer_reset(m_handles.timer);
            } else {
                // 秒表模式：从目标累计时长起步（全局目标 → 0，当前目标 setter）
                jiwei_timer_seed_from_seconds(m_handles.timer, goalSeedSeconds());
            }
        }
    } else {
        setGoalIdInternal(goalId);
        // 选择目标后重置计时（番茄钟页选择目标 → 重置计时）
        jiwei_pomodoro_reset(m_handles.pomodoro);
    }
    afterActivityMutation(); // 切目标会停表：时钟要重新判断
}

void SessionController::setGoalId(const QString &goalId)
{
    const bool changed = goalId != m_goalId;
    setGoalIdInternal(goalId); // 无条件写（探针的注册表回读依赖这一点）

    // `计时服务` 的当前目标 setter：**在 setter 里**按新目标把秒表
    // 起步值补上（不是只由 `selectGoal` 做）。"只换目标"的调用（番茄钟页清空目标、
    // 探针）仍走这里；少了这一截就会"换了目标却看不到累计时长"（秒表从 0 起）。
    //
    // 三条守卫按当前设计处理：
    //   * 计时器在跑（IsActive）→ 不动，避免打断正在进行的计时；
    //   * 只有秒表模式按累计时长起步（秒表模式判断）；
    //   * 目标没变 → 不重播种（这里没有这条守卫，但"只换目标"的入口重复点同一项
    //     目标不该把秒表打回起点）。
    if (!changed || isHandleActive()) {
        return;
    }
    if (m_kind != TimerKind::Timer) {
        return; // 番茄钟：番茄钟服务当前目标 setter 也不动计时
    }
    if (jiwei_timer_is_stopwatch(m_handles.timer)) {
        // 全局目标 → 0（`if (... Id == "global-goal")` 分支）
        jiwei_timer_seed_from_seconds(m_handles.timer, goalSeedSeconds());
    }
    // 倒计时模式：setter 在这里**不**重置（重置只发生在 `selectGoal` 里），
    // 这里同样不碰，保持"仅换目标"。
}

void SessionController::switchGoalPreservingTimerState(const QString &goalId)
{
    // 倒计时/番茄钟保持 `setGoalId` 的"只换目标、不动计时"语义：不结算、不 reset。
    if (m_kind != TimerKind::Timer || !jiwei_timer_is_stopwatch(m_handles.timer)) {
        setGoalId(goalId);
        return;
    }
    // 同一目标不算"换目标"（与 `selectGoal` 的早退同一条口径）。
    if (goalId == m_goalId) {
        return;
    }

    const bool wasActive = jiwei_timer_is_active(m_handles.timer) != 0;
    const bool hadSession = jiwei_timer_is_session_started(m_handles.timer) != 0;
    if (hadSession) {
        // 运行中/暂停中：旧目标这一段先落一条记录（与 selectGoal / stopAndRecord 同一种）；
        // take 会停表并清掉 session_started，下面才能按新目标播种。
        settleStopwatchSegment();
    }
    setGoalIdInternal(goalId);
    syncActiveState();
    jiwei_timer_seed_from_seconds(m_handles.timer, goalSeedSeconds());
    if (wasActive) {
        // 保留运行状态：从新目标的累计时长继续跑，之后的时间只记新目标。
        jiwei_timer_toggle_play_pause(m_handles.timer);
        syncActiveState();
    }
    afterActivityMutation(); // 换目标会停/起表：时钟要重新判断
}

void SessionController::clearGoal()
{
    // 停表、目标设为全局目标、计时复位。
    //
    // 秒表清空目标等于"换到全局目标"：先把旧目标这一段结算掉再切，否则这一段既不留
    // 记录也不保留读数（ADR-0166 的遗留项，ADR-0167）。倒计时/番茄钟仍只停表 + reset，
    // 不产生结算记录。
    if (m_kind == TimerKind::Timer && jiwei_timer_is_stopwatch(m_handles.timer)) {
        if (!isGlobalGoal()) {
            settleStopwatchSegment(); // take 同时停表
        }
    } else if (m_kind == TimerKind::Timer && jiwei_timer_is_active(m_handles.timer)) {
        jiwei_timer_toggle_play_pause(m_handles.timer);
    }
    setGoalIdInternal(QStringLiteral("global-goal"));
    syncActiveState();
    resetHandle();
    afterActivityMutation(); // 清目标会停表：时钟要重新判断
}

QString SessionController::addGoalRelativeToCurrent(const QString &title,
                                                    const QString &description, int type)
{
    // 有进行中的目标则挂为其子目标，否则加为根目标。
    // 具体写路径在 GoalPort 的实现里；控制器只决定"父目标是谁"。
    QString failure;
    const QString addedId = m_ports.goals.addGoal(
        isGlobalGoal() ? QString() : m_goalId, title, description, type, &failure);
    if (addedId.isEmpty()) {
        // 失败原因交给调用方提示（此前这里静默返回空串，界面上什么都没有）。
        m_lastGoalError = failure.isEmpty() ? QStringLiteral("目标没能添加，请稍后重试。") : failure;
        return QString();
    }
    m_lastGoalError.clear();
    // 页面/小组件目标切到新目标（SelectGoal 语义：停表、倒计时重置、秒表从新目标起步）
    selectGoal(addedId);
    return addedId;
}

int SessionController::goalSeedSeconds() const
{
    // 秒表从目标累计时长起步（无目标 → 0，当前目标 setter）
    if (m_kind != TimerKind::Timer || isGlobalGoal()) {
        return 0;
    }
    return m_ports.goals.elapsedSeconds(m_goalId);
}

void SessionController::purgeGoalReferences(const QStringList &removedIds)
{
    // 被删目标正是当前目标：回到全局目标。当前目标
    // 置空（旧实现写注册表 NULL、视图保留过期副本继续记账，这里统一为全局目标哨兵）。
    if (removedIds.contains(m_goalId)) {
        setGoalIdInternal(QStringLiteral("global-goal"));
    }
}

QString SessionController::conflictMessage() const
{
    // 互斥：同一目标不能同时被两种计时器计时。
    // **口径本身在 `session/SessionConflict.h` 的纯函数里**（有测试），这里只负责把
    // "另一侧现在什么状态"查出来传进去——此前这段判断连同中文提示都写在这里，
    // 要测就得把整个 AppContext 与两个句柄都造出来。
    if (m_other == nullptr) {
        return QString();
    }
    return sessionConflictMessage(m_kind, m_other->isHandleActive(), m_goalId, m_other->goalId(),
                                  m_other->kind());
}

QString SessionController::togglePlayPause()
{
    if (!isHandleActive()) {
        // 只在"开始"方向检查互斥（暂停不受限）
        if (const QString conflict = conflictMessage(); !conflict.isEmpty()) {
            return conflict;
        }
    }
    if (m_kind == TimerKind::Pomodoro) {
        jiwei_pomodoro_toggle_play_pause(m_handles.pomodoro);
    } else {
        jiwei_timer_toggle_play_pause(m_handles.timer);
    }
    syncActiveState();
    afterActivityMutation(); // 开始/暂停：时钟跟着起停
    return QString();
}

void SessionController::tick()
{
    if (m_kind == TimerKind::Pomodoro) {
        jiwei_pomodoro_tick(m_handles.pomodoro);
        int duration = 0;
        int wasWork = 0;
        if (jiwei_pomodoro_take_completed(m_handles.pomodoro, &duration, &wasWork)) {
            ++m_naturalCompletions;
            // 番茄自然完成：提示音（计时槽，ADR-0019）+ 记录整段时长
            m_ports.sound.playTimerSound();
            recordSession(duration, wasWork ? 0 : 1, false);
            // 自然完成后计时器已停止：刷新运行标记（另一个计时器的互斥判定读的是实时状态，
            // 这里只需要让探针记录跟上）
            syncActiveState();
        }
    } else {
        jiwei_timer_tick(m_handles.timer);
        int elapsed = 0;
        if (jiwei_timer_take_completed(m_handles.timer, &elapsed)) {
            ++m_naturalCompletions;
            // 倒计时自然完成：提示音（同一个计时槽）+ 记录（isStopRecord=0 → "完成了一次倒计时"）
            m_ports.sound.playTimerSound();
            recordSession(elapsed, 3, false);
            syncActiveState();
        }
    }
}

void SessionController::stopAndRecord()
{
    if (m_kind == TimerKind::Pomodoro) {
        const bool wasWork = jiwei_pomodoro_is_work_session(m_handles.pomodoro);
        const int elapsed = jiwei_pomodoro_take_stop_elapsed(m_handles.pomodoro);
        if (elapsed > 0) {
            recordSession(elapsed, wasWork ? 0 : 1, true);
        }
    } else {
        int timerType = 0;
        const int elapsed = jiwei_timer_take_stop_elapsed(m_handles.timer, &timerType);
        if (elapsed > 0) {
            // 按当前设计：isStopRecord=false（秒表文案两种取值相同；
            // 倒计时统一为"完成了一次倒计时"）
            recordSession(elapsed, timerType, timerType != 3);
        }
    }
    syncActiveState();
    afterActivityMutation(); // 停止：时钟要重新判断
}

void SessionController::recordSession(int elapsedSeconds, int timerType, bool isStopRecord)
{
    if (m_goalId.isEmpty()) {
        return;
    }
    const SessionWriteResult result = m_ports.sessions.recordSession(
        m_goalId, elapsedSeconds, timerType, isStopRecord);
    if (result.ok) {
        return; // 成功不提示（一次动作只提示一次）
    }
    // 写入失败只报告这一次（手动停止 / 自然完成 / 换目标结算各算一次动作）。
    // 没有装配回调（测试、探针）就不提示，记录行为保持不变。
    if (m_sessionWriteFailure) {
        m_sessionWriteFailure(result.error);
    }
}

} // namespace jiwei
