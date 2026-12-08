#include "data/AlarmRepository.h"

#include "appcontext.h"
#include "core/CoreError.h"
#include "core/Guard.h"
#include "data/DataChange.h"

namespace jiwei
{

namespace
{
using AlarmsGuard = HandleGuard<jiwei_alarms_free>;

/// 借用指针 → QString（行里的字符串指向句柄内部，随句柄存活，不释放）。
QString borrowed(const char *text)
{
    return text != nullptr ? QString::fromUtf8(text) : QString();
}

QVector<const jiwei_alarm_page_row_t *> pageRows(jiwei_alarms_handle *handle)
{
    QVector<const jiwei_alarm_page_row_t *> rows;
    const int total = jiwei_alarms_pages_batch(handle, nullptr, 0);
    if (total <= 0) {
        return rows;
    }
    rows.resize(total);
    const int written = jiwei_alarms_pages_batch(handle, rows.data(), total);
    if (written != total) {
        rows.resize(qMax(0, written));
    }
    return rows;
}

QVector<const jiwei_alarm_row_t *> alarmRows(jiwei_alarms_handle *handle, const QString &pageId)
{
    QVector<const jiwei_alarm_row_t *> rows;
    const QByteArray pageBytes = pageId.toUtf8();
    const int total = jiwei_alarms_alarms_batch(handle, pageBytes.constData(), nullptr, 0);
    if (total <= 0) {
        return rows;
    }
    rows.resize(total);
    const int written =
        jiwei_alarms_alarms_batch(handle, pageBytes.constData(), rows.data(), total);
    if (written != total) {
        rows.resize(qMax(0, written));
    }
    return rows;
}
} // namespace

AlarmRepository::AlarmRepository(const AppContext *context) : m_context(context) {}

void AlarmRepository::ensureBound() const
{
    if (m_bound || m_context == nullptr || m_context->watcher == nullptr) {
        return;
    }
    m_bound = true;
    QObject::connect(m_context->watcher, &Watcher::dataChangedPaths, this,
                     &AlarmRepository::onWatchedPathsChanged);
}

void AlarmRepository::onWatchedPathsChanged(const QVector<QString> &paths)
{
    // 只对自己读的那一份反应（ADR-0074）：goals / sessions / settings 的变化与闹钟无关。
    if (m_context != nullptr && anyPathChanged(paths, {m_context->alarmsPath})) {
        emit changed();
    }
}

AlarmsSnapshot AlarmRepository::snapshot() const
{
    ensureBound();
    AlarmsSnapshot snapshot;
    if (m_context == nullptr || m_context->alarmsPath.isEmpty()) {
        return snapshot;
    }

    const QByteArray pathBytes = m_context->alarmsPath.toUtf8();
    AlarmsGuard handle(jiwei_alarms_load(pathBytes.constData()));
    if (handle.isNull()) {
        // 只有路径非法 / 分配失败才走到这里；坏文件仍是一份可用句柄。
        snapshot.loadError = coreerror::last();
        return snapshot;
    }

    FfiString loadError(jiwei_alarms_load_error(handle.get()));
    snapshot.loadError = loadError.value();
    if (!snapshot.loadError.isEmpty()) {
        qWarning("alarms.json 读不出来（已用空白「日常」，原文件未动）：%s",
                 qPrintable(snapshot.loadError));
    }

    FfiString selected(jiwei_alarms_selected_page(handle.get()));
    snapshot.selectedPageId = selected.value();

    const QVector<const jiwei_alarm_page_row_t *> pages = pageRows(handle.get());
    snapshot.pages.reserve(pages.size());
    for (const jiwei_alarm_page_row_t *row : pages) {
        if (row == nullptr) {
            continue;
        }
        AlarmPage page;
        page.id = borrowed(row->id);
        page.name = borrowed(row->name);
        page.enabled = row->enabled != 0;

        const QVector<const jiwei_alarm_row_t *> alarms = alarmRows(handle.get(), page.id);
        page.alarms.reserve(alarms.size());
        for (const jiwei_alarm_row_t *alarmRow : alarms) {
            if (alarmRow == nullptr) {
                continue;
            }
            Alarm alarm;
            alarm.id = borrowed(alarmRow->id);
            alarm.pageId = borrowed(alarmRow->page_id);
            alarm.time = borrowed(alarmRow->time);
            alarm.timeValid = alarmRow->time_valid != 0;
            alarm.label = borrowed(alarmRow->label);
            alarm.sound = borrowed(alarmRow->sound);
            alarm.enabled = alarmRow->enabled != 0;
            alarm.lastFired.date = borrowed(alarmRow->last_fired_date);
            alarm.lastFired.time = borrowed(alarmRow->last_fired_time);
            page.alarms.append(alarm);
        }
        // 顺序由核心 `alarms_batch` 给（HH:mm / 文本 / id）；这里不再二次排序，
        // 免得判据在两侧各长一份（排序是 02 的对外行为）。
        snapshot.pages.append(page);
    }
    return snapshot;
}

QString AlarmRepository::selectedPageId() const
{
    return snapshot().selectedPageId;
}

QString AlarmRepository::loadError() const
{
    return snapshot().loadError;
}

void AlarmRepository::reload()
{
    emit changed();
}

void AlarmRepository::rebaseOwnWrite()
{
    if (m_context != nullptr && m_context->watcher != nullptr
        && !m_context->alarmsPath.isEmpty()) {
        m_context->watcher->rebase(m_context->alarmsPath);
    }
}

AlarmMutationResult AlarmRepository::finish(bool ok)
{
    AlarmMutationResult result;
    result.success = ok;
    if (!ok) {
        result.error = coreerror::last();
        result.kind = alarmErrorKind(result.error);
    } else {
        // 写操作本身也是一次读取：确保监视器订阅已绑好，再对齐基线并通知页面。
        ensureBound();
        // 写完先把监视器基线对齐到这份文件，免得下一拍把自己的写报成外部改动。
        rebaseOwnWrite();
        emit changed();
    }
    return result;
}

AlarmMutationResult AlarmRepository::withHandle(
    const std::function<bool(jiwei_alarms_handle *)> &apply)
{
    if (m_context == nullptr || m_context->alarmsPath.isEmpty()) {
        return finish(false);
    }
    const QByteArray path = m_context->alarmsPath.toUtf8();
    AlarmsGuard handle(jiwei_alarms_load(path.constData()));
    if (handle.isNull()) {
        return finish(false);
    }
    return finish(apply(handle.get()));
}

AlarmMutationResult AlarmRepository::setSelectedPage(const QString &pageId)
{
    const QByteArray id = pageId.toUtf8();
    return withHandle([&id](jiwei_alarms_handle *handle) {
        return jiwei_alarms_set_selected_page(handle, id.constData()) != 0;
    });
}

AlarmMutationResult AlarmRepository::addPage(const QString &name)
{
    QString newId;
    AlarmMutationResult result = withHandle([&name, &newId](jiwei_alarms_handle *handle) {
        const QByteArray nameBytes = name.toUtf8();
        FfiString id(jiwei_alarms_add_page(handle, nameBytes.constData()));
        if (id.isNull()) {
            return false;
        }
        newId = id.value();
        return true;
    });
    if (result.success) {
        result.id = newId;
    }
    return result;
}

AlarmMutationResult AlarmRepository::renamePage(const QString &pageId, const QString &name)
{
    const QByteArray id = pageId.toUtf8();
    const QByteArray nameBytes = name.toUtf8();
    return withHandle([&id, &nameBytes](jiwei_alarms_handle *handle) {
        return jiwei_alarms_rename_page(handle, id.constData(), nameBytes.constData()) != 0;
    });
}

AlarmMutationResult AlarmRepository::setPageEnabled(const QString &pageId, bool enabled)
{
    const QByteArray id = pageId.toUtf8();
    return withHandle([&id, enabled](jiwei_alarms_handle *handle) {
        return jiwei_alarms_set_page_enabled(handle, id.constData(), enabled ? 1 : 0) != 0;
    });
}

AlarmMutationResult AlarmRepository::deletePage(const QString &pageId)
{
    const QByteArray id = pageId.toUtf8();
    return withHandle([&id](jiwei_alarms_handle *handle) {
        return jiwei_alarms_delete_page(handle, id.constData()) != 0;
    });
}

AlarmMutationResult AlarmRepository::addAlarm(const QString &pageId, const QString &time,
                                              const QString &label, const QString &sound,
                                              bool enabled)
{
    const QByteArray page = pageId.toUtf8();
    const QByteArray timeBytes = time.toUtf8();
    const QByteArray labelBytes = label.toUtf8();
    const QByteArray soundBytes = sound.toUtf8();
    QString newId;
    AlarmMutationResult result = withHandle(
        [&page, &timeBytes, &labelBytes, &soundBytes, enabled,
         &newId](jiwei_alarms_handle *handle) {
            FfiString id(jiwei_alarms_add_alarm(handle, page.constData(), timeBytes.constData(),
                                                labelBytes.constData(), soundBytes.constData(),
                                                enabled ? 1 : 0));
            if (id.isNull()) {
                return false;
            }
            newId = id.value();
            return true;
        });
    if (result.success) {
        result.id = newId;
    }
    return result;
}

AlarmMutationResult AlarmRepository::updateAlarm(const QString &alarmId, const QString &time,
                                                 const QString &label, const QString &sound,
                                                 bool enabled)
{
    const QByteArray id = alarmId.toUtf8();
    const QByteArray timeBytes = time.toUtf8();
    const QByteArray labelBytes = label.toUtf8();
    const QByteArray soundBytes = sound.toUtf8();
    return withHandle([&id, &timeBytes, &labelBytes, &soundBytes,
                       enabled](jiwei_alarms_handle *handle) {
        return jiwei_alarms_update_alarm(handle, id.constData(), timeBytes.constData(),
                                         labelBytes.constData(), soundBytes.constData(),
                                         enabled ? 1 : 0)
               != 0;
    });
}

AlarmMutationResult AlarmRepository::setAlarmEnabled(const QString &alarmId, bool enabled)
{
    const QByteArray id = alarmId.toUtf8();
    return withHandle([&id, enabled](jiwei_alarms_handle *handle) {
        return jiwei_alarms_set_alarm_enabled(handle, id.constData(), enabled ? 1 : 0) != 0;
    });
}

AlarmMutationResult AlarmRepository::deleteAlarm(const QString &alarmId)
{
    const QByteArray id = alarmId.toUtf8();
    return withHandle([&id](jiwei_alarms_handle *handle) {
        return jiwei_alarms_delete_alarm(handle, id.constData()) != 0;
    });
}

AlarmMutationResult AlarmRepository::markFired(const QVector<AlarmFiredMark> &marks)
{
    // 三条平行数组的底层 QByteArray 必须比指针活得久；先全部装好，再取指针。
    QVector<QByteArray> idBytes;
    QVector<QByteArray> dateBytes;
    QVector<QByteArray> timeBytes;
    idBytes.reserve(marks.size());
    dateBytes.reserve(marks.size());
    timeBytes.reserve(marks.size());
    for (const AlarmFiredMark &mark : marks) {
        idBytes.append(mark.alarmId.toUtf8());
        dateBytes.append(mark.date.toUtf8());
        timeBytes.append(mark.time.toUtf8());
    }
    QVector<const char *> ids;
    QVector<const char *> dates;
    QVector<const char *> times;
    ids.reserve(marks.size());
    dates.reserve(marks.size());
    times.reserve(marks.size());
    for (int index = 0; index < marks.size(); ++index) {
        ids.append(idBytes.at(index).constData());
        dates.append(dateBytes.at(index).constData());
        times.append(timeBytes.at(index).constData());
    }

    return withHandle([&ids, &dates, &times, count = marks.size()](jiwei_alarms_handle *handle) {
        return jiwei_alarms_mark_fired_many(handle, ids.data(), dates.data(), times.data(),
                                            int(count))
               != 0;
    });
}

} // namespace jiwei
