// 闹钟调度器：60s 粗表 + due ± 2min 内 1s 细表；只读注入的快照，只发 `due`。
//
// 它不读文件、不碰音频 / UI，时间只用 `QDateTime` 墙钟（不用 QElapsedTimer 判到点）。
// 生产装配把快照源接到 `AlarmRepository::snapshot()`，把 `AlarmRepository::changed()`
// 接到 `snapshotChanged()`；测试注入假时钟 + 假快照，直接调 `tickCoarse / tickFine`。
//
// `pending` 保证同一组在 `resolve()` 前不重复发；签名（选中页 + 页总开关 + 每条
// id/enabled/time）变化时清 pending 并把 `catchUpFrom` 设为 now（事后变化不追溯）。
// 只改文本 / 音效 / 页名不改变签名，cutoff 保持原值。
#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>

#include "alarms/alarm_decision.h"

class QTimer;

namespace jiwei
{

class AlarmScheduler : public QObject
{
    Q_OBJECT

public:
    using SnapshotSource = std::function<AlarmsSnapshot()>;
    using Clock = std::function<QDateTime()>;

    /// `source` 是唯一的读取入口；`clock` 为空时用 `QDateTime::currentDateTime()`。
    explicit AlarmScheduler(SnapshotSource source, Clock clock = {}, QObject *parent = nullptr);
    ~AlarmScheduler() override;

    /// 首次评估（`catchUpFrom = now - 120s`）并起表；重复调用无副作用。
    void start();
    /// 停两只表并清 pending / 已解决集合。
    void stop();

    /// 快照变了（仓库 `changed()` / 测试改快照后调用）：立即评估并重排表。
    /// 签名变化 → 清 pending、`catchUpFrom = now`；否则 cutoff 不变。
    void snapshotChanged();

    /// 响铃控制器处理完这一组后调用；同组不再重发（跨应响分钟 / 次日是新键）。
    /// `fired` 只表达控制器的结果，调度器两种都记为已解决（05 的口径：不无限重发）。
    void resolve(const QVector<AlarmOccurrence> &group, bool fired);

    /// 测试 / 探针直接驱动的两拍（真实运行时由 QTimer 调）。
    void tickCoarse();
    void tickFine();

    bool coarseRunning() const;
    bool fineRunning() const;
    int coarseWakeups() const { return m_coarseWakeups; }
    int fineWakeups() const { return m_fineWakeups; }

    QDateTime lastCatchUpFrom() const { return m_catchUpFrom; }
    QDateTime lastNow() const { return m_lastNow; }
    /// startup / normal / resume / rollback / policy / snapshot。
    QString lastClockMode() const { return m_lastClockMode; }

signals:
    /// 这一拍该响的一组；调用方负责合并、显示、播放与 resolve。
    void due(QVector<AlarmOccurrence> group);

private:
    void tick(bool fine);
    void evaluate(const AlarmsSnapshot &snapshot, const QDateTime &now, const QString &mode);
    void retime(const AlarmsSnapshot &snapshot, const QDateTime &now);
    void pruneHandled(const QDate &today);

    static bool isActive(const AlarmsSnapshot &snapshot);
    static QString signatureOf(const AlarmsSnapshot &snapshot);
    static bool withinFineWindow(const AlarmsSnapshot &snapshot, const QDateTime &now);

    SnapshotSource m_source;
    Clock m_clock;
    QTimer *m_coarse = nullptr;
    QTimer *m_fine = nullptr;

    bool m_started = false;
    QDateTime m_lastTick;
    QDateTime m_catchUpFrom;
    QDateTime m_lastNow;
    QString m_signature;
    QString m_lastClockMode;

    /// 已发出、等待 resolve 的 occurrence key。
    QSet<QString> m_pending;
    /// 已 resolve 的 occurrence key → 应响日；只保留昨天 / 今天，次日同闹钟是新键。
    QHash<QString, QDate> m_handled;

    int m_coarseWakeups = 0;
    int m_fineWakeups = 0;
};

} // namespace jiwei
