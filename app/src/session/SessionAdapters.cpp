#include "session/SessionAdapters.h"

#include "appcontext.h"
#include "audio/AudioService.h"
#include "core/CoreError.h"
#include "data/GoalRepository.h"

#include <QDebug>
#include <QElapsedTimer>

namespace jiwei
{

RepositoryGoalPort::RepositoryGoalPort(const AppContext &context)
    : m_context(context)
{
}

QString RepositoryGoalPort::title(const QString &goalId) const
{
    return m_context.goals != nullptr ? m_context.goals->title(goalId) : QString();
}

int RepositoryGoalPort::elapsedSeconds(const QString &goalId) const
{
    return m_context.goals != nullptr ? m_context.goals->durations(goalId).elapsedSeconds : 0;
}

QString RepositoryGoalPort::addGoal(const QString &parentId, const QString &title,
                                    const QString &description, int type, QString *error)
{
    if (m_context.goals == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("目标数据还没准备好。");
        }
        return QString();
    }

    QString addedId;
    QString failure;
    m_context.goals->edit([&](GoalRepository::Edit &edit) {
        // 空父目标 = 加根目标；否则挂为子目标。
        const MutationResult result = parentId.isEmpty()
                                          ? edit.addRootGoal(title, description, type)
                                          : edit.addSubGoal(parentId, title, description, type);
        if (!result.success) {
            failure = result.error;
            return;
        }
        addedId = result.id;
    });
    if (error != nullptr) {
        *error = failure;
    }
    return addedId;
}

FileSessionSink::FileSessionSink(const AppContext &context)
    : m_context(context)
{
}

SessionWriteResult FileSessionSink::recordSession(const QString &goalId, int elapsedSeconds,
                                                  int timerType, bool isStopRecord)
{
    QElapsedTimer timer;
    timer.start();
    quint64 hitsBefore = 0;
    quint64 missesBefore = 0;
    quint64 entries = 0;
    jiwei_goals_snapshot_stats(&hitsBefore, &missesBefore, &entries);
    const bool stamped = !m_context.goalsStamp.isEmpty();

    // 失败原因交回控制器（ADR-0167），不再只落在日志里。成功时为空。
    QString failure;
    if (m_context.goals == nullptr) {
        // 装配未完成（测试 / 早期退出）：保留旧的按路径入口，行为不变。
        const int recorded = jiwei_record_session(
            m_context.goalsPath.toUtf8().constData(),
            m_context.sessionsPath.toUtf8().constData(), goalId.toUtf8().constData(),
            elapsedSeconds, timerType, isStopRecord ? 1 : 0);
        if (recorded == 0) {
            failure = coreerror::last();
            if (failure.isEmpty()) {
                failure = QStringLiteral("核心没有说明原因。");
            }
            qWarning("jiwei: 记录会话失败：%s", qUtf8Printable(failure));
        }
    } else {
        // 复用现有写会话：`openForWrite()` 带 goalsStamp（ADR-0151），记录不再按路径整份
        // 解析 goals；写成功后 `save_to()` 发布新快照，`edit()` 把指纹交回 AppContext。
        // goals 与 sessions 现在在核心侧同一个提交边界里：会话没写进去时 goals 也已回滚，
        // 这里**必须看返回值**，不能把失败当成静默成功（探针与日志都按真实结果记）。
        MutationResult result;
        const bool opened = m_context.goals->edit([&](GoalRepository::Edit &edit) {
            result = edit.recordSession(goalId, elapsedSeconds, timerType, isStopRecord);
        });
        if (!opened) {
            failure = QStringLiteral("没能打开目标数据（本次未写入）");
            qWarning("jiwei: 记录会话失败：%s", qUtf8Printable(failure));
        } else if (!result.success) {
            failure = result.error;
            qWarning("jiwei: 记录会话失败（goals 与 sessions 均未改动）：%s",
                     qUtf8Printable(failure));
        }
    }

    quint64 hitsAfter = 0;
    quint64 missesAfter = 0;
    jiwei_goals_snapshot_stats(&hitsAfter, &missesAfter, &entries);
    m_lastStats.micros = timer.nsecsElapsed() / 1000;
    m_lastStats.snapshotHits = hitsAfter - hitsBefore;
    m_lastStats.snapshotMisses = missesAfter - missesBefore;
    // 旧入口按路径整份解析一次；带指纹的写会话只有未命中才会解析；没有指纹时
    // `openForWrite()` 退化成每次整份解析。
    if (m_context.goals == nullptr) {
        m_lastStats.goalsParses = elapsedSeconds > 0 ? 1 : 0;
    } else if (stamped) {
        m_lastStats.goalsParses = m_lastStats.snapshotMisses;
    } else {
        m_lastStats.goalsParses = 1;
    }
    return failure.isEmpty() ? SessionWriteResult{true, {}} : SessionWriteResult{false, failure};
}

void AudioSoundPort::playTimerSound()
{
    AudioService::instance().playTimerSound();
}

} // namespace jiwei
