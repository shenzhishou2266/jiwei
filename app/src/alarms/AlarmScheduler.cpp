#include "alarms/AlarmScheduler.h"

#include <QTimeZone>
#include <QTimer>

#include <algorithm>

namespace jiwei
{

namespace
{
constexpr int kCoarseIntervalMs = 60000;
constexpr int kFineIntervalMs = 1000;
constexpr int kGraceSeconds = 120;
constexpr int kFineWindowSeconds = 120;

QTime parsedTime(const Alarm &alarm)
{
    return QTime::fromString(alarm.time, QStringLiteral("HH:mm"));
}

bool usable(const Alarm &alarm)
{
    return alarm.enabled && alarm.timeValid && parsedTime(alarm).isValid();
}

/// 今天 / 昨天 / 明天：跨日窗口与 ±2min 都要看这三天的同一 HH:mm。
QDateTime dueOn(const QDate &day, const QTime &time, const QDateTime &now)
{
    return QDateTime(day, time, now.timeZone());
}
} // namespace

AlarmScheduler::AlarmScheduler(SnapshotSource source, Clock clock, QObject *parent)
    : QObject(parent), m_source(std::move(source)), m_clock(std::move(clock))
{
    if (!m_clock) {
        m_clock = []() { return QDateTime::currentDateTime(); };
    }
    m_coarse = new QTimer(this);
    m_coarse->setInterval(kCoarseIntervalMs);
    m_fine = new QTimer(this);
    m_fine->setInterval(kFineIntervalMs);
    connect(m_coarse, &QTimer::timeout, this, [this]() { tickCoarse(); });
    connect(m_fine, &QTimer::timeout, this, [this]() { tickFine(); });
}

AlarmScheduler::~AlarmScheduler() = default;

void AlarmScheduler::start()
{
    if (m_started) {
        return;
    }
    m_started = true;
    const QDateTime now = m_clock();
    const AlarmsSnapshot snapshot = m_source ? m_source() : AlarmsSnapshot{};
    m_lastTick = now;
    m_lastNow = now;
    m_catchUpFrom = now.addSecs(-kGraceSeconds);
    m_signature = signatureOf(snapshot);
    m_pending.clear();
    m_handled.clear();
    evaluate(snapshot, now, QStringLiteral("startup"));
    retime(snapshot, now);
}

void AlarmScheduler::stop()
{
    m_started = false;
    m_coarse->stop();
    m_fine->stop();
    m_pending.clear();
    m_handled.clear();
}

void AlarmScheduler::snapshotChanged()
{
    if (!m_started) {
        return;
    }
    const QDateTime now = m_clock();
    const AlarmsSnapshot snapshot = m_source ? m_source() : AlarmsSnapshot{};
    const QString signature = signatureOf(snapshot);
    const bool signatureChanged = signature != m_signature;
    const bool rolledBack = m_lastTick.isValid() && now < m_lastTick;

    if (signatureChanged) {
        // 切页 / 页总开关 / 单条启用 / 改时间 / 增删：pending 失效，事后不追溯。
        m_pending.clear();
        m_handled.clear();
    }
    m_signature = signature;
    m_lastTick = now;
    m_lastNow = now;

    QString mode;
    if (rolledBack) {
        m_catchUpFrom = now;
        mode = QStringLiteral("rollback");
    } else if (signatureChanged) {
        m_catchUpFrom = now;
        mode = QStringLiteral("policy");
    } else {
        // 只改文本 / 音效 / 页名：立即评估，但 cutoff 不动。
        mode = QStringLiteral("snapshot");
    }
    evaluate(snapshot, now, mode);
    retime(snapshot, now);
}

void AlarmScheduler::resolve(const QVector<AlarmOccurrence> &group, bool fired)
{
    Q_UNUSED(fired);
    for (const AlarmOccurrence &occurrence : group) {
        const QString key = alarmOccurrenceKey(occurrence);
        m_pending.remove(key);
        m_handled.insert(key, occurrence.dueDate);
    }
    if (m_lastNow.isValid()) {
        pruneHandled(m_lastNow.date());
    }
}

void AlarmScheduler::tickCoarse()
{
    tick(false);
}

void AlarmScheduler::tickFine()
{
    tick(true);
}

bool AlarmScheduler::coarseRunning() const
{
    return m_coarse->isActive();
}

bool AlarmScheduler::fineRunning() const
{
    return m_fine->isActive();
}

void AlarmScheduler::tick(bool fine)
{
    if (fine) {
        ++m_fineWakeups;
    } else {
        ++m_coarseWakeups;
    }
    if (!m_started) {
        return;
    }

    const QDateTime now = m_clock();
    const AlarmsSnapshot snapshot = m_source ? m_source() : AlarmsSnapshot{};

    QString mode = QStringLiteral("normal");
    if (m_lastTick.isValid()) {
        if (now < m_lastTick) {
            // 系统时钟往回拨：cutoff = now，不补、不重复。
            m_catchUpFrom = now;
            mode = QStringLiteral("rollback");
        } else {
            // 细表正常约 1s、粗表约 60s；超过各自 resumeGap 才按休眠处理。
            const qint64 gapSeconds = m_lastTick.secsTo(now);
            const qint64 resumeGapSeconds = fine ? 5 : 90;
            if (gapSeconds > resumeGapSeconds) {
                m_catchUpFrom = now.addSecs(-kGraceSeconds);
                mode = QStringLiteral("resume");
            }
        }
    }
    m_lastTick = now;
    m_lastNow = now;

    if (!isActive(snapshot)) {
        m_lastClockMode = mode;
        m_coarse->stop();
        m_fine->stop();
        return;
    }
    evaluate(snapshot, now, mode);
    retime(snapshot, now);
}

void AlarmScheduler::evaluate(const AlarmsSnapshot &snapshot, const QDateTime &now,
                              const QString &mode)
{
    m_lastClockMode = mode;
    m_lastNow = now;
    if (!isActive(snapshot)) {
        return;
    }

    QHash<QString, FiredMark> lastFired;
    for (const AlarmPage &page : snapshot.pages) {
        for (const Alarm &alarm : page.alarms) {
            lastFired.insert(alarm.id, alarm.lastFired);
        }
    }

    const QVector<AlarmOccurrence> candidates =
        dueAlarms(now, snapshot, lastFired, m_catchUpFrom, kGraceSeconds);
    pruneHandled(now.date());

    QVector<AlarmOccurrence> fresh;
    for (const AlarmOccurrence &occurrence : candidates) {
        const QString key = alarmOccurrenceKey(occurrence);
        if (m_pending.contains(key) || m_handled.contains(key)) {
            continue;
        }
        fresh.append(occurrence);
    }
    if (fresh.isEmpty()) {
        return;
    }
    for (const AlarmOccurrence &occurrence : fresh) {
        m_pending.insert(alarmOccurrenceKey(occurrence));
    }
    emit due(fresh);
}

void AlarmScheduler::retime(const AlarmsSnapshot &snapshot, const QDateTime &now)
{
    if (!isActive(snapshot)) {
        m_coarse->stop();
        m_fine->stop();
        return;
    }
    // 有活跃闹钟：60s 粗表一直走；粗拍（以及启动 / 快照变化）顺手决定细表起停。
    if (!m_coarse->isActive()) {
        m_coarse->start();
    }
    if (withinFineWindow(snapshot, now)) {
        if (!m_fine->isActive()) {
            m_fine->start();
        }
    } else {
        m_fine->stop();
    }
}

void AlarmScheduler::pruneHandled(const QDate &today)
{
    // 只留昨天 / 今天：次日同一闹钟是新的 occurrence key，自然还能再响。
    const QDate oldest = today.addDays(-1);
    for (auto it = m_handled.begin(); it != m_handled.end();) {
        if (it.value() < oldest) {
            it = m_handled.erase(it);
        } else {
            ++it;
        }
    }
}

bool AlarmScheduler::isActive(const AlarmsSnapshot &snapshot)
{
    const AlarmPage *page = snapshot.selectedPage();
    if (page == nullptr || !page->enabled) {
        return false;
    }
    for (const Alarm &alarm : page->alarms) {
        if (usable(alarm)) {
            return true;
        }
    }
    return false;
}

QString AlarmScheduler::signatureOf(const AlarmsSnapshot &snapshot)
{
    QString signature = snapshot.selectedPageId + QLatin1Char('|');
    const AlarmPage *page = snapshot.selectedPage();
    if (page == nullptr) {
        return signature + QStringLiteral("missing");
    }
    signature += page->id;
    signature += page->enabled ? QStringLiteral("|1") : QStringLiteral("|0");

    QVector<const Alarm *> alarms;
    alarms.reserve(page->alarms.size());
    for (const Alarm &alarm : page->alarms) {
        alarms.append(&alarm);
    }
    std::sort(alarms.begin(), alarms.end(),
              [](const Alarm *left, const Alarm *right) { return left->id < right->id; });
    for (const Alarm *alarm : alarms) {
        signature += QLatin1Char('|') + alarm->id;
        signature += alarm->enabled ? QStringLiteral(":1:") : QStringLiteral(":0:");
        signature += alarm->time;
    }
    return signature;
}

bool AlarmScheduler::withinFineWindow(const AlarmsSnapshot &snapshot, const QDateTime &now)
{
    const AlarmPage *page = snapshot.selectedPage();
    if (page == nullptr || !page->enabled) {
        return false;
    }
    const QDate today = now.date();
    for (const Alarm &alarm : page->alarms) {
        if (!usable(alarm)) {
            continue;
        }
        const QTime time = parsedTime(alarm);
        for (const int dayOffset : {-1, 0, 1}) {
            const QDateTime due = dueOn(today.addDays(dayOffset), time, now);
            if (!due.isValid()) {
                continue;
            }
            if (now >= due.addSecs(-kFineWindowSeconds)
                && now <= due.addSecs(kFineWindowSeconds)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace jiwei
