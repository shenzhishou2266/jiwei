// 会话编排的四个接缝：控制器只认这四个动作，不认整个 AppContext。
//
// 为什么要有这一层（架构审查 06）：`SessionController` 原来收 `const AppContext &`，
// 实现里直接取 `goals`、`goalsPath` / `sessionsPath`、`AudioService::instance()`；
// 于是"计时器编排"无法脱离应用构造，测试只能复制构建图（重编 5 个 .cpp、链
// QtMultimedia、建 AppContext 与 FFI 句柄）。现在把真正用到的动作从接缝递进去：
//
//   GoalPort    读标题 / 读累计时长 / 在当前目标下添加子目标
//   SessionSink 写会话（一次计时落盘）
//   SoundPort   计时完成时响提示音
//   ClockSink   "该不该走"变了（注册表据此重判时钟，ADR-0077）
//
// 生产装配在 `session/SessionAdapters.*`（真适配器）；测试用假实现。控制器与注册表
// 因此住进 `jiwei_session` 这个只依赖 Qt Core 与计时句柄的库。
#pragma once

#include <QString>

namespace jiwei
{

/// 控制器需要目标数据做的三件事。
class GoalPort
{
public:
    virtual ~GoalPort() = default;
    /// 目标标题；全局目标 / 空 id 返回空串。
    virtual QString title(const QString &goalId) const = 0;
    /// 目标自身累计秒数（秒表起步值）；全局目标 / 空 id 返回 0。
    virtual int elapsedSeconds(const QString &goalId) const = 0;
    /// 在当前目标下添加子目标（`parentId` 为空 = 加根目标）。
    /// 成功返回新目标 id；失败返回空串，原因写进 `error`（可为 nullptr）。
    virtual QString addGoal(const QString &parentId, const QString &title,
                            const QString &description, int type, QString *error) = 0;
};

/// 一次会话写入的结果。
///
/// 此前 `recordSession` 返回 void：`FileSessionSink` 写失败只 `qWarning`，控制器照常
/// 换目标/播种，用户完全不知道这一段时长丢了。现在把"写没写成 + 核心给的原因"交回
/// 调用方，由控制器经窄回调提示（ADR-0167）。
///
/// `ok` 默认 false：假实现只填了 `error` 而忘了 `ok` 时按失败处理——宁可多报一次，
/// 也不把没发生的写当成成功（与 `GoalMutationOutcome::opened` 同一条取舍）。
struct SessionWriteResult
{
    bool ok = false;
    QString error;
};

/// 会话记录的写出口：一次计时结束/停止时落一条会话。
class SessionSink
{
public:
    virtual ~SessionSink() = default;
    virtual SessionWriteResult recordSession(const QString &goalId, int elapsedSeconds,
                                             int timerType, bool isStopRecord) = 0;
};

/// 计时完成时的提示音出口（计时槽，ADR-0019）。
class SoundPort
{
public:
    virtual ~SoundPort() = default;
    virtual void playTimerSound() = 0;
};

/// "该不该走"变了：注册表用它重新判断时钟该不该转。
class ClockSink
{
public:
    virtual ~ClockSink() = default;
    virtual void activityChanged() = 0;
};

/// 控制器构造时收下的四个接缝。引用不拥有实现，寿命由装配处保证。
struct SessionPorts
{
    GoalPort &goals;
    SessionSink &sessions;
    SoundPort &sound;
    ClockSink &clock;
};

} // namespace jiwei
