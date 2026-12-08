#include "alarms/AlarmRingController.h"

#include <QTimer>

#include <algorithm>

namespace jiwei
{
namespace
{
const Alarm *findAlarm(const AlarmPage &page, const QString &alarmId)
{
    for (const Alarm &alarm : page.alarms) {
        if (alarm.id == alarmId) {
            return &alarm;
        }
    }
    return nullptr;
}

QString soundOf(const AlarmPage &page, const QString &alarmId)
{
    const Alarm *alarm = findAlarm(page, alarmId);
    if (alarm == nullptr || alarm->sound.isEmpty()) {
        return QStringLiteral("音效一");
    }
    return alarm->sound;
}

bool sameItem(const AlarmRingItem &left, const AlarmRingItem &right)
{
    return left.alarmId == right.alarmId && left.dueDate == right.dueDate
           && left.dueTime == right.dueTime;
}
} // namespace

AlarmRingController::AlarmRingController(SnapshotSource source, MarkFired markFired, Clock clock,
                                         QObject *parent)
    : QObject(parent)
    , m_source(std::move(source))
    , m_markFired(std::move(markFired))
    , m_clock(std::move(clock))
{
    if (!m_clock) {
        m_clock = []() { return QDateTime::currentDateTime(); };
    }
    m_soundEnabledSource = []() { return true; };
    m_timerArm = [this](int milliseconds, std::function<void()> onTimeout) {
        QTimer::singleShot(milliseconds, this, std::move(onTimeout));
    };
}

AlarmRingController::~AlarmRingController()
{
    // 退出 / 数据目录切换：不等待、不写额外状态，只保证声音停掉。
    if (m_stopSound) {
        m_stopSound();
    }
}

void AlarmRingController::setSoundPort(PlaySound play, StopSound stop)
{
    m_playSound = std::move(play);
    m_stopSound = std::move(stop);
}

void AlarmRingController::setSoundEnabledSource(SoundEnabled source)
{
    m_soundEnabledSource = source ? std::move(source) : []() { return true; };
}

void AlarmRingController::setResolve(Resolve resolve)
{
    m_resolve = std::move(resolve);
}

void AlarmRingController::setTimerArm(TimerArm arm)
{
    if (arm) {
        m_timerArm = std::move(arm);
    }
}

QVector<AlarmRingItem> AlarmRingController::recheckedItems(const AlarmPage &page,
                                                           const QVector<AlarmOccurrence> &group)
{
    QVector<AlarmRingItem> items;
    items.reserve(group.size());
    for (const AlarmOccurrence &occurrence : group) {
        const Alarm *alarm = findAlarm(page, occurrence.alarmId);
        if (alarm == nullptr || !alarm->enabled || !alarm->timeValid) {
            continue;
        }
        AlarmRingItem item;
        item.alarmId = alarm->id;
        item.label = alarm->label;
        item.dueDate = occurrence.dueDate;
        item.dueTime = occurrence.dueTime;
        items.append(item);
    }
    std::sort(items.begin(), items.end(), alarmRingItemLess);
    return items;
}

bool AlarmRingController::containsItem(const QVector<AlarmRingItem> &items,
                                       const AlarmRingItem &candidate)
{
    return std::any_of(items.begin(), items.end(),
                       [&candidate](const AlarmRingItem &item) { return sameItem(item, candidate); });
}

void AlarmRingController::onDue(const QVector<AlarmOccurrence> &group)
{
    const AlarmsSnapshot snapshot = m_source ? m_source() : AlarmsSnapshot{};
    const AlarmPage *page = snapshot.page(snapshot.selectedPageId);

    // 最后一道闸：页仍是选中页且总开关开、闹钟仍存在 + 启用 + TimeValid。
    if (page == nullptr || !page->enabled) {
        if (m_resolve) {
            m_resolve(group, false);
        }
        return;
    }
    QVector<AlarmRingItem> items = recheckedItems(*page, group);
    if (items.isEmpty()) {
        if (m_resolve) {
            m_resolve(group, false);
        }
        return;
    }

    if (isRinging() && m_state.pageId == page->id) {
        mergeIntoRing(items, group);
        return;
    }
    if (isRinging()) {
        // 不同页（理论上已被切页先停掉）：先停当前，再按新组开一轮。
        stopInternal(false);
    }
    startRing(*page, items, group, soundOf(*page, items.first().alarmId));
}

void AlarmRingController::startRing(const AlarmPage &page, const QVector<AlarmRingItem> &items,
                                    const QVector<AlarmOccurrence> &group, const QString &soundName)
{
    ++m_generation;
    m_state = AlarmRing{};
    m_state.pageId = page.id;
    m_state.pageName = page.name;
    m_state.items = items;
    std::sort(m_state.items.begin(), m_state.items.end(), alarmRingItemLess);
    m_state.startedAt = m_clock();
    if (!m_state.startedAt.isValid()) {
        m_state.startedAt = QDateTime::currentDateTime();
    }
    m_state.deadline = m_state.startedAt.addMSecs(m_ringDurationMs);
    m_state.soundName = soundName;
    m_state.soundEnabled = m_soundEnabledSource ? m_soundEnabledSource() : true;

    // 先写 LastFired 再出声；写失败不阻止响铃，本进程仍不重复响。
    m_markFailureReported = false;
    m_lastMarkError.clear();
    if (m_markFired && !m_markFired(m_state.items, &m_lastMarkError)) {
        if (m_lastMarkError.isEmpty()) {
            m_lastMarkError = QStringLiteral("闹钟标记没能保存");
        }
        if (!m_markFailureReported) {
            m_markFailureReported = true;
            emit markFailed(m_lastMarkError);
        }
    }
    if (m_resolve) {
        m_resolve(group, true);
    }
    if (m_state.soundEnabled && m_playSound) {
        m_playSound(m_state.soundName);
    }
    armTimeout();
    emitState();
}

void AlarmRingController::mergeIntoRing(const QVector<AlarmRingItem> &items,
                                        const QVector<AlarmOccurrence> &group)
{
    QVector<AlarmRingItem> fresh;
    for (const AlarmRingItem &candidate : items) {
        if (!containsItem(m_state.items, candidate)) {
            fresh.append(candidate);
        }
    }

    if (!fresh.isEmpty()) {
        m_state.items.append(fresh);
        std::sort(m_state.items.begin(), m_state.items.end(), alarmRingItemLess);
        // 只写新并入的条目；deadline 不延长、音色不变。
        m_lastMarkError.clear();
        if (m_markFired && !m_markFired(fresh, &m_lastMarkError)) {
            if (m_lastMarkError.isEmpty()) {
                m_lastMarkError = QStringLiteral("闹钟标记没能保存");
            }
            if (!m_markFailureReported) {
                m_markFailureReported = true;
                emit markFailed(m_lastMarkError);
            }
        }
        emitState();
    }
    // 整组（含重复项）都算已解决：pending 不跨越 10 秒。
    if (m_resolve) {
        m_resolve(group, true);
    }
}

void AlarmRingController::armTimeout()
{
    const quint64 generation = m_generation;
    m_timerArm(m_ringDurationMs, [this, generation]() {
        if (generation != m_generation || !isRinging()) {
            return; // 手动关 / 已换一轮：这一发是旧表
        }
        stopInternal(true);
    });
}

void AlarmRingController::refresh()
{
    if (!isRinging()) {
        return;
    }
    const AlarmsSnapshot snapshot = m_source ? m_source() : AlarmsSnapshot{};
    const AlarmPage *page = snapshot.page(m_state.pageId);

    // 选中页变了 / 页被删 / 页总开关关：停声 + 清状态，保持已响，切回不恢复。
    if (page == nullptr || snapshot.selectedPageId != m_state.pageId || !page->enabled) {
        stopInternal(true);
        return;
    }

    bool changed = page->name != m_state.pageName;
    m_state.pageName = page->name;

    QVector<AlarmRingItem> kept;
    kept.reserve(m_state.items.size());
    for (const AlarmRingItem &item : m_state.items) {
        const Alarm *alarm = findAlarm(*page, item.alarmId);
        if (alarm == nullptr || !alarm->enabled || !alarm->timeValid) {
            changed = true; // 删单条 / 关单条启用：从卡片移除
            continue;
        }
        AlarmRingItem updated = item;
        updated.label = alarm->label; // 改文本跟随；改时间 / 改音效不打断这一轮
        if (updated.label != item.label) {
            changed = true;
        }
        kept.append(updated);
    }

    if (kept.isEmpty()) {
        stopInternal(true);
        return;
    }
    std::sort(kept.begin(), kept.end(), alarmRingItemLess);
    for (int index = 0; index < kept.size() && !changed; ++index) {
        changed = !sameItem(kept.at(index), m_state.items.at(index))
                  || kept.at(index).label != m_state.items.at(index).label;
    }
    m_state.items = kept;
    if (changed) {
        emitState();
    }
}

void AlarmRingController::reapplySoundSetting()
{
    if (!isRinging()) {
        return;
    }
    const bool enabled = m_soundEnabledSource ? m_soundEnabledSource() : true;
    if (enabled == m_state.soundEnabled) {
        return;
    }
    m_state.soundEnabled = enabled;
    if (!enabled && m_stopSound) {
        m_stopSound(); // 关掉就立即停声；10 秒与卡片继续。再打开不续响。
    }
    emitState();
}

void AlarmRingController::closeRing()
{
    stopInternal(true);
}

void AlarmRingController::stop()
{
    stopInternal(true);
}

void AlarmRingController::stopInternal(bool emitChange)
{
    const bool wasRinging = isRinging();
    ++m_generation; // 让已经排上的单发超时失效
    if (m_stopSound) {
        m_stopSound();
    }
    m_state = AlarmRing{};
    m_markFailureReported = false;
    if (emitChange && wasRinging) {
        emitState();
    }
}

void AlarmRingController::emitState()
{
    emit ringingChanged(m_state);
}

} // namespace jiwei
