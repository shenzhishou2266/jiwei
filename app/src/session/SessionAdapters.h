// 会话编排的生产适配器：把 AppContext / AudioService 接到 `SessionPorts` 的四个动作上。
//
// 这一层只在 app 目标里编译；`jiwei_session` 库本身不认识 AppContext、GoalRepository
// 或 AudioService（架构审查 06）。测试用假实现，不经过这里。
#pragma once

#include "session/SessionPorts.h"

namespace jiwei
{

struct AppContext;

/// `GoalPort` 的真实现：读 GoalRepository，添加目标走同一条写会话。
class RepositoryGoalPort : public GoalPort
{
public:
    explicit RepositoryGoalPort(const AppContext &context);

    QString title(const QString &goalId) const override;
    int elapsedSeconds(const QString &goalId) const override;
    QString addGoal(const QString &parentId, const QString &title, const QString &description,
                    int type, QString *error) override;

private:
    const AppContext &m_context;
};

/// 一次记录的探针读数（`--debug-clock-gate` 的自然完成段）。
///
/// `micros` 是整个 `recordSession()` 的墙钟；快照命中/未命中与解析次数只统计这一次调用
/// 期间（Rust 读快照是进程内累计计数器，这里取差值）。`goalsParses == 0` 表示这次记录
/// 没有重新解析 goals.json（命中了 ADR-0151 的读快照）。
struct RecordSessionStats
{
    qint64 micros = -1;
    quint64 snapshotHits = 0;
    quint64 snapshotMisses = 0;
    quint64 goalsParses = 0;
};

/// `SessionSink` 的真实现：一次计时落一条会话（路径随数据目录切换即时生效）。
/// 写入结果（`opened` / 核心 `success` 与错误文本）交回控制器，由装配处提示
/// （ADR-0167）；日志仍保留，便于探针/排障对上同一次失败。
class FileSessionSink : public SessionSink
{
public:
    explicit FileSessionSink(const AppContext &context);

    SessionWriteResult recordSession(const QString &goalId, int elapsedSeconds, int timerType,
                                     bool isStopRecord) override;

    /// 最近一次 `recordSession()` 的探针读数（只读；不改记录行为）。
    RecordSessionStats lastRecordStats() const { return m_lastStats; }

private:
    const AppContext &m_context;
    RecordSessionStats m_lastStats;
};

/// `SoundPort` 的真实现：计时槽提示音仍由 AudioService 那一份实现决定。
class AudioSoundPort : public SoundPort
{
public:
    void playTimerSound() override;
};

} // namespace jiwei
