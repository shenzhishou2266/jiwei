// 响铃控制器：Idle / Ringing 一个 10 秒状态（决定票 05）。
//
// 控制器住在 app 层（MainWindow 持有），只读注入的快照、写注入的 `markFired`、
// 调注入的音频端口；不读文件、不碰页面。测试用假时钟 + 假音频 + 假仓库 / 调度器端口。
//
// 顺序：调度器 `due` → 逐条复核 → 置 Ringing → `markFired`（逐条自己的应响日 + 时分，
// 一次事务）→ `resolve(true)` → 播音频 → 单发 10 秒表 → 发 `ringingChanged`。
// 被复核全部挡掉 → `resolve(false)`、不写 LastFired、不响。
#pragma once

#include <QDate>
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QTime>
#include <QVector>
#include <QtGlobal>

#include <functional>

#include "alarms/AlarmRing.h"
#include "alarms/alarm_decision.h"

namespace jiwei
{

class AlarmRingController : public QObject
{
    Q_OBJECT

public:
    using SnapshotSource = std::function<AlarmsSnapshot()>;
    using Clock = std::function<QDateTime()>;
    /// 一次写入这一组标记；返回 false 时 error 是原因（写失败不阻止响铃）。
    using MarkFired = std::function<bool(const QVector<AlarmRingItem> &, QString *error)>;
    using Resolve = std::function<void(const QVector<AlarmOccurrence> &, bool fired)>;
    using PlaySound = std::function<void(const QString &soundName)>;
    using StopSound = std::function<void()>;
    /// 单发定时器端口：`milliseconds` 后调 `onTimeout`。测试注入捕获回调，不等真实 10 秒。
    using TimerArm = std::function<void(int milliseconds, std::function<void()> onTimeout)>;
    using SoundEnabled = std::function<bool()>;

    explicit AlarmRingController(SnapshotSource source, MarkFired markFired, Clock clock = {},
                                 QObject *parent = nullptr);
    ~AlarmRingController() override;

    void setSoundPort(PlaySound play, StopSound stop);
    void setSoundEnabledSource(SoundEnabled source);
    void setResolve(Resolve resolve);
    void setTimerArm(TimerArm arm);

    AlarmRing state() const { return m_state; }
    bool isRinging() const { return m_state.isRinging(); }
    /// 最近一次 `markFired` 的失败原因（空 = 成功 / 还没写过）。
    QString lastMarkError() const { return m_lastMarkError; }
    /// 与响铃状态同一个时钟（页面进度条用它，别另取 `currentDateTime()`）。
    QDateTime now() const { return m_clock ? m_clock() : QDateTime::currentDateTime(); }
    int ringDurationMs() const { return m_ringDurationMs; }

    /// 调度器发来一组到点候选。
    void onDue(const QVector<AlarmOccurrence> &group);
    /// 仓库变了：选中页 / 页总开关 / 删除 / 禁用时停或减项；改名 / 改文本只更新卡片。
    void refresh();
    /// settings.json 变了：更新卡片上的总开关文案；关掉时立即停声，再打开不续响。
    void reapplySoundSetting();
    /// 手动关闭（按钮 / Esc）：立即停声并清状态。
    void closeRing();
    /// 数据目录切换 / 退出：停声并清状态。
    void stop();

signals:
    void ringingChanged(jiwei::AlarmRing ring);
    /// LastFired 写失败（一轮响铃只报一次）：响铃不因此停止或缩短。
    void markFailed(const QString &error);

private:
    void startRing(const AlarmPage &page, const QVector<AlarmRingItem> &items,
                   const QVector<AlarmOccurrence> &group, const QString &soundName);
    void mergeIntoRing(const QVector<AlarmRingItem> &items,
                       const QVector<AlarmOccurrence> &group);
    void stopInternal(bool emitChange);
    void armTimeout();
    void emitState();

    static QVector<AlarmRingItem> recheckedItems(const AlarmPage &page,
                                                 const QVector<AlarmOccurrence> &group);
    static bool containsItem(const QVector<AlarmRingItem> &items, const AlarmRingItem &candidate);

    SnapshotSource m_source;
    MarkFired m_markFired;
    Clock m_clock;
    Resolve m_resolve;
    PlaySound m_playSound;
    StopSound m_stopSound;
    TimerArm m_timerArm;
    SoundEnabled m_soundEnabledSource;

    AlarmRing m_state;
    QString m_lastMarkError;
    bool m_markFailureReported = false;
    int m_ringDurationMs = 10000;
    quint64 m_generation = 0;
};

} // namespace jiwei
