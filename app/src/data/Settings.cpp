#include "data/Settings.h"

#include "core/CoreError.h"
#include "core/Guard.h"
#include "jiwei_ffi.h"

#include <QFileInfo>
#include <QObject>
#include <QtGlobal>

#include <utility>

namespace jiwei
{

namespace
{
/// 测试注入的路径来源（空 = 用默认的 `%APPDATA%/积微/settings.json`）。
std::function<QString()> g_pathProvider;

/// 把句柄里的快照装配成 Qt 类型。
AppSettings assemble(jiwei_settings_handle *handle)
{
    const jiwei_settings_snapshot_t snapshot = jiwei_settings_snapshot(handle);
    AppSettings settings;
    settings.themeIsDark = snapshot.theme_is_dark != 0;
    settings.workDuration = snapshot.work_duration;
    settings.breakDuration = snapshot.break_duration;
    settings.longBreakDuration = snapshot.long_break_duration;
    settings.sessionsBeforeLongBreak = snapshot.sessions_before_long_break;
    settings.countdownDefaultDays = snapshot.countdown_default_days;
    settings.countdownDefaultHours = snapshot.countdown_default_hours;
    settings.countdownDefaultMinutes = snapshot.countdown_default_minutes;
    settings.countdownDefaultSeconds = snapshot.countdown_default_seconds;
    settings.notificationSoundEnabled = snapshot.notification_sound_enabled != 0;
    settings.notificationSoundVolume = snapshot.notification_sound_volume;
    settings.whiteNoiseEnabled = snapshot.white_noise_enabled != 0;
    settings.widgetWindowEnabled = snapshot.widget_window_enabled != 0;
    settings.widgetWindowTopmost = snapshot.widget_window_topmost != 0;
    settings.autoShowWidgetOnMinimize = snapshot.auto_show_widget_on_minimize != 0;
    settings.migratedLegacyTimelineKinds = snapshot.migrated_legacy_timeline_kinds != 0;
    settings.widgetWindowLeft = snapshot.widget_window_left;
    settings.widgetWindowTop = snapshot.widget_window_top;
    settings.closeBehavior = snapshot.close_behavior == 1 ? CloseBehavior::Exit
                                                           : CloseBehavior::Tray;
    settings.autostartEnabled = snapshot.autostart_enabled != 0;
    settings.trayHintShown = snapshot.tray_hint_shown != 0;
    settings.autoCheckUpdates = snapshot.auto_check_updates != 0;
    settings.lastUpdateAttemptAt = snapshot.last_update_attempt_at;
    settings.lastUpdateSuccessAt = snapshot.last_update_success_at;
    return settings;
}
} // namespace

QString Settings::settingsPath()
{
    // 与早期实现同一个文件（%APPDATA%/积微/settings.json）。这里是它唯一的拼装点。
    // 测试可以用 setFilePathProvider() 把它指到临时目录（见文件头与 SettingsText 测试）。
    if (g_pathProvider) {
        const QString injected = g_pathProvider();
        if (!injected.isEmpty()) {
            return injected;
        }
    }
    return qEnvironmentVariable("APPDATA") + QStringLiteral("/积微/settings.json");
}

QString Settings::filePath()
{
    return settingsPath();
}

void Settings::setFilePathProvider(std::function<QString()> provider)
{
    g_pathProvider = std::move(provider);
    // 位置变了：读句柄与快照立刻作废，下一次 current() 读新位置的文件。
    instance().reload();
}

Settings &Settings::instance()
{
    // 进程内单例，只在 GUI 线程使用（与 AudioService::instance() 同风格），不做加锁。
    // 用函数内静态对象而不是 new：析构在退出时跑，读句柄得以释放（进程退出时若仍持有
    // 句柄会是一次泄漏——无害但没必要）。
    static Settings instance;
    return instance;
}

Settings::~Settings()
{
    if (m_readHandle != nullptr) {
        jiwei_settings_free(m_readHandle);
        m_readHandle = nullptr;
    }
}

void Settings::ensureReadHandle()
{
    const QString path = settingsPath();
    if (m_readHandle != nullptr && m_readPath == path) {
        return;
    }
    // 新建句柄（首次访问、或路径变了）。**只建句柄，不动快照**——快照该不该装配由
    // refresh() 判断。这里刻意不把"句柄刚建"当成"快照要装配"的依据：本函数还有别的入口
    // （字符串访问器、dataStoragePath()），它们可能在第一次 refresh() 之前就把句柄建好，
    // 那样 refresh() 会看到"句柄已就绪"而跳过装配，快照永远停在默认值。
    if (m_readHandle != nullptr) {
        jiwei_settings_free(m_readHandle);
        m_readHandle = nullptr;
    }
    m_readHandle = jiwei_settings_load(path.toUtf8().constData());
    m_readPath = m_readHandle != nullptr ? path : QString();
    // 句柄换了 → 快照与它不再对应，必须重新装配。
    m_snapshotValid = false;
}

void Settings::refresh()
{
    if (m_snapshotValid && m_readHandle != nullptr) {
        return;
    }
    ensureReadHandle();
    if (m_readHandle == nullptr) {
        return;
    }
    m_snapshot = assemble(m_readHandle);
    m_snapshotValid = true;
    ++m_revision;
}

void Settings::reload()
{
    // 直接丢弃快照与读句柄：句柄一起重建，于是数据目录切换后一定读到新目录里的文件，
    // 也不必再关心"句柄记的指纹是哪一次的"（那个判断整个搬去了 data/DataChange.*）。
    if (m_readHandle != nullptr) {
        jiwei_settings_free(m_readHandle);
        m_readHandle = nullptr;
    }
    m_readPath.clear();
    m_snapshotValid = false;
}

template <typename Fn>
void Settings::withReadHandle(Fn &&body)
{
    ensureReadHandle();
    if (m_readHandle == nullptr) {
        return;
    }
    body(m_readHandle);
}

template <typename Fn>
bool Settings::withWriteHandle(Fn &&body, bool countWrite)
{
    // 写侧每次都开一个临时句柄（不碰读侧那个常驻句柄）：Rust 侧的合并写要"从磁盘读最新"，
    // 与读侧共用句柄会让它拿到的不是磁盘内容。
    HandleGuard<jiwei_settings_free> handle(jiwei_settings_load(settingsPath().toUtf8().constData()));
    if (handle.isNull()) {
        return false;
    }
    if (body(handle.get())) {
        // 写成功 → **读侧整个作废**（读句柄 + 快照），由下一次读自行重建并重读文件。
        //
        // 这里曾经只做"`m_snapshot = assemble(写侧句柄)` + 标快照有效"，理由是"写侧那个句柄
        // 刚写出的就是磁盘内容，读侧快照与它一致"。那句话对**标量**成立（快照确实重装了），
        // 但对**字符串档**不成立：`notificationSoundName()` / `soundSourcesText()` /
        // `whiteNoiseStatesText()` / `dataStoragePath()` 读的是那个**长期持有的读句柄**，
        // 它内存里还是写之前那份——于是"设置页改完声音、再打开一次设置页显示的还是老值"。
        // 这个缺陷一直存在，直到"一次写四个字段"的提示音槽位给了它一条能测出来的路径
        // （`SettingsTest::soundsAreWrittenTogetherAndReadBack`）。
        //
        // 用 reload() 而不是就地修句柄：它正是 ADR-0008 那条"读侧失效"的既有机制，
        // 外部改动与自身写入因此走同一条路（也省掉一次指纹哈希——反正要重读）。
        reload();
        if (countWrite) {
            ++m_writeCount;
        }
        // 让变更监视器把自己这条路径的基线对齐到刚写完的文件
        // （否则监视器会在下一个 tick 把"自己写的那次"报成外部改动，白触发一轮刷新）。
        // 带上路径：监视器只重算这一份（ADR-0085），不为无关的大文件重读重哈希。
        notifyChanged();
        return true;
    }
    return false;
}

const AppSettings &Settings::current()
{
    // 只读快照：新鲜度由 data/DataChange.* 的 Watcher 驱动 reload()，这里不再每次比指纹
    // （那意味着每次调用都整读一遍 settings.json 并哈希——小组件的 100ms 刷新会放大成 10 次/秒）。
    refresh();
    return m_snapshot;
}

QString Settings::notificationSoundName()
{
    QString result;
    withReadHandle([&result](jiwei_settings_handle *handle) {
        result = FfiString(
                     jiwei_settings_snapshot_text(handle, JIWEI_SETTINGS_TEXT_NOTIFICATION_NAME))
                     .value();
    });
    return result;
}

QString Settings::soundSourcesText()
{
    QString result;
    withReadHandle([&result](jiwei_settings_handle *handle) {
        result = FfiString(
                     jiwei_settings_snapshot_text(handle, JIWEI_SETTINGS_TEXT_SOUND_SOURCES))
                     .value();
    });
    return result;
}

QString Settings::dataStoragePath()
{
    QString result;
    withReadHandle([&result](jiwei_settings_handle *handle) {
        result = FfiString(
                     jiwei_settings_snapshot_text(handle, JIWEI_SETTINGS_TEXT_DATA_STORAGE_PATH))
                     .value();
    });
    return result;
}

QString Settings::whiteNoiseStatesText()
{
    QString result;
    withReadHandle([&result](jiwei_settings_handle *handle) {
        result = FfiString(jiwei_settings_white_noise_states(handle)).value();
    });
    return result;
}

QString Settings::skippedUpdateVersion()
{
    QString result;
    withReadHandle([&result](jiwei_settings_handle *handle) {
        result = FfiString(jiwei_settings_snapshot_text(
                               handle, JIWEI_SETTINGS_TEXT_SKIPPED_UPDATE_VERSION))
                     .value();
    });
    return result;
}

QString Settings::asrModelId()
{
    QString result;
    withReadHandle([&result](jiwei_settings_handle *handle) {
        result = FfiString(
                     jiwei_settings_snapshot_text(handle, JIWEI_SETTINGS_TEXT_ASR_MODEL_ID))
                     .value();
    });
    return result;
}

void Settings::onChanged(QObject *owner, const std::function<void(const QString &path)> &callback)
{
    if (owner == nullptr || !callback) {
        return;
    }
    Settings &self = instance();
    // 同一 owner 重复登记 → 覆盖（与 Theme::onThemeChanged 同语义）；顺手清掉已销毁的 owner。
    for (int i = self.m_changeCallbacks.size() - 1; i >= 0; --i) {
        const QPointer<QObject> &entryOwner = self.m_changeCallbacks.at(i).owner;
        if (entryOwner.isNull() || entryOwner == owner) {
            self.m_changeCallbacks.removeAt(i);
        }
    }
    ChangeCallback entry;
    entry.owner = owner;
    entry.callback = callback;
    self.m_changeCallbacks.append(entry);
}

void Settings::notifyChanged()
{
    // 先复制出这一轮要调的回调：回调里可能再登记（那不该影响本次这一轮）。
    QVector<std::function<void(const QString &)>> pending;
    for (int i = m_changeCallbacks.size() - 1; i >= 0; --i) {
        // owner 已销毁（QPointer 自动置空）→ 顺手注销，不需要调用方记得反注册。
        if (m_changeCallbacks.at(i).owner.isNull()) {
            m_changeCallbacks.removeAt(i);
            continue;
        }
        if (m_changeCallbacks.at(i).callback) {
            pending.prepend(m_changeCallbacks.at(i).callback);
        }
    }
    const QString path = settingsPath();
    for (const std::function<void(const QString &)> &callback : pending) {
        callback(path);
    }
}

// ---- 写 ----
//
// 每次写入开一个临时句柄（不共享读侧状态），Rust 侧负责
// 「读盘最新 → 只改这个字段 → 写回」的合并写。

bool Settings::setTheme(bool dark)
{
    return withWriteHandle([dark](jiwei_settings_handle *handle) {
        return jiwei_settings_set_theme(handle, dark ? "Dark" : "Light") != 0;
    });
}

bool Settings::setWorkDuration(int minutes)
{
    return withWriteHandle([minutes](jiwei_settings_handle *handle) {
        return jiwei_settings_set_work_minutes(handle, minutes) != 0;
    });
}

bool Settings::setBreakDuration(int minutes)
{
    return withWriteHandle([minutes](jiwei_settings_handle *handle) {
        return jiwei_settings_set_break_minutes(handle, minutes) != 0;
    });
}

bool Settings::setLongBreakDuration(int minutes)
{
    return withWriteHandle([minutes](jiwei_settings_handle *handle) {
        return jiwei_settings_set_long_break_minutes(handle, minutes) != 0;
    });
}

bool Settings::setSessionsBeforeLongBreak(int count)
{
    return withWriteHandle([count](jiwei_settings_handle *handle) {
        return jiwei_settings_set_sessions_before_long_break(handle, count) != 0;
    });
}

bool Settings::setDurationsMasked(int work, int brk, int longBreak, int sessions, quint32 mask)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_durations(handle, work, brk, longBreak, sessions, mask) != 0;
    });
}

bool Settings::setCountdownDefaults(int days, int hours, int minutes, int seconds)
{
    return setCountdownDefaultsMasked(days, hours, minutes, seconds, 0xFu);
}

bool Settings::setCountdownDefaultsMasked(int days, int hours, int minutes, int seconds,
                                          quint32 mask)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_countdown_defaults_masked(handle, days, hours, minutes, seconds,
                                                             mask)
               != 0;
    });
}

bool Settings::setSounds(bool enabled, int volume, const QString &timerPresetName)
{
    return setSoundsMasked(enabled, volume, timerPresetName, 0x7u);
}

bool Settings::setSoundsMasked(bool enabled, int volume, const QString &timerPresetName,
                               quint32 mask)
{
    // 一次调用写全置位的字段（开关/音量/预设名）：一次用户保存只产生一次文件写入
    // （ADR-0019）。**`SoundSources` 不在这里**：它是用户手写、程序只读的字段，界面
    // 一次都不该碰它（ADR-0021 第 3、4 节——FFI 那个写入口连参数都没有了）。
    const QByteArray nameBytes = timerPresetName.toUtf8();
    return withWriteHandle([&](jiwei_settings_handle *handle) {
        return jiwei_settings_set_sounds_masked(handle, enabled ? 1 : 0, volume,
                                                nameBytes.constData(), mask)
               != 0;
    });
}

bool Settings::normalize()
{
    // 启动时调一次（ADR-0027）：**文件不存在就写出默认设置**；文件在就一个字节都不写。
    // **幂等**——Rust 侧文件在时连写都不进，所以这里不必自己维护"补过了"的标记。
    //
    // 为什么"文件不存在也要写"：这样"第一次打开程序、什么都不改"之后 settings.json 里就有完整
    // 默认值，后续启动只是加载它——而不是等用户改动某一项才凭空出现（此前就是这样）。
    return withWriteHandle(
        [&](jiwei_settings_handle *handle) { return jiwei_settings_normalize(handle) != 0; },
        false);
}

bool Settings::setWhiteNoise(bool enabled, const QString &statesText)
{
    return setWhiteNoiseMasked(enabled, statesText, 0x3u);
}

bool Settings::setWhiteNoiseMasked(bool enabled, const QString &statesText, quint32 mask)
{
    const QByteArray statesBytes = statesText.toUtf8();
    return withWriteHandle([&](jiwei_settings_handle *handle) {
        return jiwei_settings_set_white_noise_masked(handle, enabled ? 1 : 0,
                                                     statesBytes.constData(), mask)
               != 0;
    });
}

// ---- 预览 / 提交：连续改动只在末尾落盘一次（ADR-0085）----
//
// 这里**不自己起定时器**：一档是「预览」、一档是「提交」，两者都是纯的内存操作 + 一次写
// 句柄；什么时候提交由调用方决定（设置页是停 250ms 的单次定时器）。这样 Settings 仍然
// 不依赖 QObject / 事件循环，单测可以直接数 `writeCount()`。

void Settings::previewSounds(bool enabled, int volume, const QString &timerPresetName)
{
    m_pendingSounds.pending = true;
    m_pendingSounds.enabled = enabled;
    m_pendingSounds.volume = volume;
    m_pendingSounds.timerPresetName = timerPresetName;
}

void Settings::previewWhiteNoise(bool enabled, const QString &statesText)
{
    m_pendingWhiteNoise.pending = true;
    m_pendingWhiteNoise.enabled = enabled;
    m_pendingWhiteNoise.statesText = statesText;
}

bool Settings::commitSounds()
{
    if (!m_pendingSounds.pending) {
        return true; // 没有挂起的改动：不写盘（不是一次失败）
    }
    // 先取走再写：`setSounds` 成功后会 `notifyChanged()`，回调里若又改预览，不该被这一
    // 次提交吞掉。写失败则把待写值放回去，下一次提交/重试仍是同一份。
    const PendingSounds pending = m_pendingSounds;
    m_pendingSounds = PendingSounds{};
    const bool ok = setSounds(pending.enabled, pending.volume, pending.timerPresetName);
    if (!ok) {
        m_pendingSounds = pending;
    }
    return ok;
}

bool Settings::commitWhiteNoise()
{
    if (!m_pendingWhiteNoise.pending) {
        return true;
    }
    const PendingWhiteNoise pending = m_pendingWhiteNoise;
    m_pendingWhiteNoise = PendingWhiteNoise{};
    const bool ok = setWhiteNoise(pending.enabled, pending.statesText);
    if (!ok) {
        m_pendingWhiteNoise = pending;
    }
    return ok;
}

bool Settings::commitPendingWrites()
{
    // 两类都要试：一类失败不该把另一类挂起的改动一起丢掉。
    const bool sounds = commitSounds();
    const bool whiteNoise = commitWhiteNoise();
    return sounds && whiteNoise;
}

void Settings::discardPendingWrites()
{
    m_pendingSounds = PendingSounds{};
    m_pendingWhiteNoise = PendingWhiteNoise{};
}

bool Settings::setWidget(bool enabled, bool autoShow, bool topmost)
{
    return setWidgetMasked(enabled, autoShow, topmost, 0x7u);
}

bool Settings::setWidgetMasked(bool enabled, bool autoShow, bool topmost, quint32 mask)
{
    // FFI 这一档本来就用 -1 表示"不变"；这里把干净字段映射成 -1。
    const int enabledValue = (mask & 0x1u) != 0 ? (enabled ? 1 : 0) : -1;
    const int autoShowValue = (mask & 0x2u) != 0 ? (autoShow ? 1 : 0) : -1;
    const int topmostValue = (mask & 0x4u) != 0 ? (topmost ? 1 : 0) : -1;
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_widget(handle, enabledValue, autoShowValue, topmostValue) != 0;
    });
}

bool Settings::setDataStoragePath(const QString &path)
{
    const QByteArray pathBytes = path.toUtf8();
    return withWriteHandle([&pathBytes](jiwei_settings_handle *handle) {
        return jiwei_settings_set_data_path(handle, pathBytes.constData()) != 0;
    });
}

bool Settings::setWidgetPosition(double left, double top)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_widget_position(handle, left, top) != 0;
    });
}

bool Settings::setMigratedLegacyTimelineKinds(bool done)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_migrated_legacy_timeline_kinds(handle, done ? 1 : 0) != 0;
    });
}

bool Settings::setCloseBehavior(CloseBehavior behavior)
{
    const int value = behavior == CloseBehavior::Exit ? 1 : 0;
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_close_behavior(handle, value) != 0;
    });
}

bool Settings::setAutostartEnabled(bool enabled)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_autostart_enabled(handle, enabled ? 1 : 0) != 0;
    });
}

bool Settings::setTrayHintShown(bool shown)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_tray_hint_shown(handle, shown ? 1 : 0) != 0;
    });
}

bool Settings::setAutoCheckUpdates(bool enabled)
{
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_auto_check_updates(handle, enabled ? 1 : 0) != 0;
    });
}

bool Settings::setLastUpdateAttemptAt(qint64 unixSeconds)
{
    const qint64 value = qMax<qint64>(0, unixSeconds);
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_last_update_attempt_at(handle, value) != 0;
    });
}

bool Settings::setLastUpdateSuccessAt(qint64 unixSeconds)
{
    const qint64 value = qMax<qint64>(0, unixSeconds);
    return withWriteHandle([=](jiwei_settings_handle *handle) {
        return jiwei_settings_set_last_update_success_at(handle, value) != 0;
    });
}

bool Settings::setSkippedUpdateVersion(const QString &version)
{
    const QByteArray bytes = version.toUtf8();
    return withWriteHandle([&bytes](jiwei_settings_handle *handle) {
        return jiwei_settings_set_skipped_update_version(handle, bytes.constData()) != 0;
    });
}

bool Settings::setAsrModelId(const QString &modelId)
{
    const QByteArray bytes = modelId.toUtf8();
    return withWriteHandle([&bytes](jiwei_settings_handle *handle) {
        return jiwei_settings_set_asr_model_id(handle, bytes.constData()) != 0;
    });
}

} // namespace jiwei

