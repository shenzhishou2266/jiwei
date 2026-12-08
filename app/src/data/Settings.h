// 设置读取模块：settings.json 的**唯一读取口径**。
//
// 背景：此前 15 个调用点各自拼一遍 `jiwei_settings_load → 取字段 → jiwei_settings_free`
// （八个文件），其中两个计时页是**每秒**跑一遍只为读一个布尔值；同时 AppContext 里还有
// 一份半成品缓存（8 个字段加载后从没人读）。本模块把读取收成一条代码路径。
//
// 三件事归这里管：
//   1. 路径：settings.json 的位置只在这里拼（此前 AppContext / TimerHandles /
//      AudioService 各拼一次，还要把它当参数穿进 AudioService）。
//   2. 类型：核心把 theme 字符串判成布尔、把 bool 判成 0/1，这里统一还原成 Qt 类型，
//      调用方不再比字符串、不再看 magic int。
//   3. 快照与「什么时候该重读」：句柄与快照由本模块持有，**重读由外部通知**——
//      `data/DataChange.h` 的 Watcher 发现 settings.json 变了就调 `reload()`。
//
// 「磁盘变了没有」曾经是每次 `current()` 自己判：调 `jiwei_settings_refresh`（mtime 纳秒
// + size + 内容哈希）。那是**每次调用都整读一遍文件并哈希**，而小组件的 100ms 刷新会让它
// 每秒跑 10 次、两个计时页再各 1 次——为的只是读一个 `whiteNoiseEnabled`。现在这个判断
// 只有 Watcher 在 1s 一次地做，且用的是同一份指纹口径（goals / sessions 也用它）。
//
// **写入不归这里管。** 写侧继续用 `jiwei_settings_set_*` + 临时句柄（Rust 侧是合并写，
// 只影响这次真正改到的字段）；本模块的写方法写完就地重装配快照，发一次 `changed()`
// 让监视器把基线对齐（否则自己写的那次会被当成外部改动，白触发一轮刷新）。
// 连续改的控件（音量滑杆）另有「预览 / 提交」两档：拖动只改待写值，停手才合并成一次写
// （ADR-0085）；合并写的判据没有变。
//
// 读侧持有一个**跨调用**的句柄（`m_readHandle`）：`reload()` 之后由 `refresh()` 重建并
// 重新装配。写侧反而每次开临时句柄：合并写依赖"从磁盘读最新"，与读侧共用一个句柄会让它
// 读到自己的内存状态而不是磁盘状态。
#pragma once

#include <QPointer>
#include <QString>
#include <QVector>

#include <functional>

#include "jiwei_ffi.h"
#include "lifecycle/CloseBehavior.h"

class QObject;

namespace jiwei
{

/// 设置快照（与 jiwei_settings_snapshot_t 一一对应，但用 Qt 类型表达）。
/// 字符串字段不在结构体里（变长，按值放会引入所有权约定），走下面的 text 访问器。
struct AppSettings
{
    bool themeIsDark = false;

    int workDuration = 25;
    int breakDuration = 5;
    int longBreakDuration = 15;
    int sessionsBeforeLongBreak = 4;

    int countdownDefaultDays = 0;
    int countdownDefaultHours = 0;
    int countdownDefaultMinutes = 5;
    int countdownDefaultSeconds = 0;

    bool notificationSoundEnabled = true;
    int notificationSoundVolume = 80;

    bool whiteNoiseEnabled = false;

    bool widgetWindowEnabled = true;
    bool widgetWindowTopmost = false;
    bool autoShowWidgetOnMinimize = true;
    double widgetWindowLeft = -1.0;
    double widgetWindowTop = -1.0;

    /// 旧时间线分类的一次性迁移跑过没有（ADR-0018）。默认 false = 还没跑。
    ///
    /// 判据只在设置里，**不能从 goals.json 的形状推断**：两代编号重号（旧 2=问题 /
    /// 新 2=思考），数据答不了"这条 2 是旧的还是新的"。
    bool migratedLegacyTimelineKinds = false;

    // ---- 设置页与应用生命周期（ADR-0142–0146）----
    CloseBehavior closeBehavior = CloseBehavior::Tray;
    bool autostartEnabled = false;
    bool trayHintShown = false;
    bool autoCheckUpdates = true;
    /// UTC Unix 秒；0 = 从未。负值在核心 clamp 到 0。
    qint64 lastUpdateAttemptAt = 0;
    qint64 lastUpdateSuccessAt = 0;
};

/// 设置读取器（进程内单例，对应 AudioService::instance() 的用法）。
class Settings
{
public:
    static Settings &instance();

    /// 快照；**只读手上这一份**，不再顺带做一次文件指纹检查——「磁盘变了没有」由
    /// `data/DataChange.h` 的 Watcher 判定并调 `reload()`（见下）。这样每秒/每 100ms
    /// 的调用点不再各自整读一遍 settings.json。
    /// 引用在下一次 `current()`（或任何写方法 / `reload()`）之前有效。
    const AppSettings &current();

    /// 快照修订号：快照每重装一次（外部 `reload()` 后首次读、或本进程写成功）就 +1。
    /// 设置页拿它判断"这次显示要不要把值重新写进所有控件"；没有变化时就不写。
    /// 它不替代指纹判断，只回答"手上这份快照是不是上次装过的那一份"。
    quint64 revision() const { return m_revision; }

    // ---- 字符串字段（与快照同一份读句柄，按需取）----

    /// 提示音名（如 "音效一"；读不到时返回空串）。这是**计时槽的预设名**（读得懂的字段）。
    QString notificationSoundName();
    /// 提示音**状态槽来源**文本（每行 `槽位,来源`，'\n' 连接；读不到时返回空串）。
    ///
    /// 口径与解析在 `data/SettingsText`（ADR-0019）。**这是一个只读的口子**：字段由用户手写，
    /// 界面不显示也不改写它（ADR-0021）——所以这里只有读，没有对应的写方法。
    QString soundSourcesText();
    /// 数据存储目录（若为空，核心已回落到默认目录，故正常非空）。
    QString dataStoragePath();
    /// 白噪音各状态（每行 "名称,启用,音量"，'\\n' 连接；读不到时返回空串）。
    QString whiteNoiseStatesText();
    /// 用户跳过的更新版本号（空串 = 没跳过）。
    QString skippedUpdateVersion();
    /// 听写选中的 ASR 模型 id（空串 = 用模型目录的默认项）。
    QString asrModelId();

    // ---- 读侧失效 ----

    /// 标记快照过期：下一次 `current()` / 字符串访问器重新装配（句柄也重建，因此数据
    /// 目录切换后必然读到新文件）。由变更监视器在 settings.json 变了时调用；测试也可以直接调。
    void reload();

    /// 登记「本进程写完一次设置」的回调（对应 `Theme::onThemeChanged` 的写法：
    /// owner 销毁时自动注销，同一 owner 重复登记会覆盖）。
    ///
    /// 存在意义：变更监视器要据此把自己那条路径的基线对齐到刚写完的文件，否则下一个 tick
    /// 会把「自己写的那次」报成外部改动，白触发一轮刷新。参数是**刚写的那一份文件路径**：
    /// 监视器因此只重算这一份的指纹，不为无关的大文件（goals.json）重读重哈希（ADR-0085）。
    ///
    /// 这里刻意**不用 Q_OBJECT 信号**：Settings 与 DataChange 编在同一个静态库里，
    /// AUTOMOC 会为带 Q_OBJECT 的类生成一份 moc 并编进 mocs_compilation，与本 TU 里的
    /// 定义在静态库内直接 LNK2005（实测）。回调表既躲开这个问题，也不需要 QObject 基类。
    static void onChanged(QObject *owner, const std::function<void(const QString &path)> &callback);

    /// settings.json 的路径——**本模块是它唯一的拼装点**（变更监视器要盯这个文件、
    /// 需要路径，别让调用方再拼一遍 `qEnvironmentVariable("APPDATA") + "/积微/..."`）。
    static QString filePath();

    /// 覆盖 settings.json 的位置（**测试用**：让设置这条缝能指着临时目录跑，
    /// 不必再靠"进程级改 `%APPDATA%`"这种只能端到端做的办法）。
    ///
    /// 传空的 provider 恢复默认（`%APPDATA%/积微/settings.json`）。覆盖会立刻丢弃读句柄与
    /// 快照，所以调用后第一次 `current()` 一定读到新位置的文件。
    static void setFilePathProvider(std::function<QString()> provider);

    // ---- 写：单字段写入（内部是「读盘最新 → 只改这个字段 → 写回」）----
    //
    // 不做整包写回：同一个 settings.json 还有别的写入者（另一个句柄、早期实现），
    // 写回内存里的整包快照会把别人后写的字段回退。全部成功返回 true。
    //
    // 写侧不共享读侧那个常驻句柄——每次写入开一个临时句柄、写完即释放，
    // 于是两边互不改动对方的状态。

    bool setTheme(bool dark);
    bool setWorkDuration(int minutes);
    bool setBreakDuration(int minutes);
    bool setLongBreakDuration(int minutes);
    bool setSessionsBeforeLongBreak(int count);
    /// 番茄钟时长组的**部分写**：mask 的 bit0..bit3 对应专注 / 休息 / 长休息 /
    /// 长休息间隔。同组多字段仍只开一个写句柄、只落盘一次（ADR-0019）。
    bool setDurationsMasked(int work, int brk, int longBreak, int sessions, quint32 mask);
    bool setCountdownDefaults(int days, int hours, int minutes, int seconds);
    /// 倒计时默认值的部分写：mask 的 bit0..bit3 对应天 / 时 / 分 / 秒。
    bool setCountdownDefaultsMasked(int days, int hours, int minutes, int seconds, quint32 mask);
    /// 提示音设置：开关 + 音量 + 计时槽预设名。**一次写全**（而不是拆成两次写），让一次用户
    /// 保存只产生一次文件写入（ADR-0019）。
    ///
    /// **没有 sourcesText 这一项**：`SoundSources` 是用户手写、程序只读的字段（ADR-0021）。
    bool setSounds(bool enabled, int volume, const QString &timerPresetName);
    /// 提示音的部分写：mask 的 bit0 = 开关、bit1 = 音量、bit2 = 预设名。
    bool setSoundsMasked(bool enabled, int volume, const QString &timerPresetName, quint32 mask);
    bool setWhiteNoise(bool enabled, const QString &statesText);
    /// 白噪音的部分写：mask 的 bit0 = 启用、bit1 = 状态文本。
    bool setWhiteNoiseMasked(bool enabled, const QString &statesText, quint32 mask);
    bool setWidget(bool enabled, bool autoShow, bool topmost);
    /// 小组件的部分写：mask 的 bit0..bit2 对应启用 / 最小化自动显示 / 置顶。
    bool setWidgetMasked(bool enabled, bool autoShow, bool topmost, quint32 mask);
    bool setDataStoragePath(const QString &path);
    bool setWidgetPosition(double left, double top);
    /// 标记"旧时间线分类的一次性迁移跑过了"（ADR-0018）。
    bool setMigratedLegacyTimelineKinds(bool done);

    // ---- 设置页与应用生命周期（ADR-0142–0146）----
    bool setCloseBehavior(CloseBehavior behavior);
    bool setAutostartEnabled(bool enabled);
    bool setTrayHintShown(bool shown);
    bool setAutoCheckUpdates(bool enabled);
    bool setLastUpdateAttemptAt(qint64 unixSeconds);
    bool setLastUpdateSuccessAt(qint64 unixSeconds);
    /// 空串 = 清空「跳过此版本」。
    bool setSkippedUpdateVersion(const QString &version);
    /// 听写用哪一条 ASR：空串 = 回到模型目录的默认项。
    bool setAsrModelId(const QString &modelId);

    // ---- 写：预览 / 提交（滑杆这类「连续改、只落盘一次」的字段）----
    //
    // 拖动音量滑杆时 `valueChanged` 每格都会来一次（一次拖动最多约 100 格）。每一格都走
    // `setSounds` 的话，就是 100 次「读盘 + 解析 + 写整份 + reload + 通知」——落盘的却只需要
    // 最后一格。这里把**改内存里的待写值**与**落盘**分成两档：
    //   - `preview*` 只记下最新值，不碰磁盘；调用方仍按格让 AudioService 即时生效，
    //     所以听感不退化（只是把「存」推迟到这一串改动的末尾）；
    //   - `commit*` 才走**一次**单字段合并写（语义与 `set*` 完全相同：读盘最新 → 只改
    //     这一组字段 → 写回）。没有挂起的预览时不写盘。
    //
    // 一次拖动因此 = 一次写盘、一次 `notifyChanged()`。什么时候调 `commit*` 由调用方定
    // （设置页是停 250ms 的单次定时器），但**唯一写盘的那一下在这里**。
    void previewSounds(bool enabled, int volume, const QString &timerPresetName);
    void previewWhiteNoise(bool enabled, const QString &statesText);
    /// 把挂起的预览落盘一次（没挂起 → 返回 true，不写盘）。
    bool commitSounds();
    bool commitWhiteNoise();
    /// 两类都落盘（切页 / 退出前兜一次）。返回值是两者是否都成功。
    bool commitPendingWrites();
    /// 丢掉还没提交的预览（测试隔离用；正常路径应当 `commit*`）。
    void discardPendingWrites();
    /// 本进程成功写入 settings.json 的次数（单测 / 探针的判据）。
    qint64 writeCount() const { return m_writeCount; }

    /// **首次运行**把默认设置写出来（ADR-0027），启动时调一次（`main.cpp`）：**文件不存在就先写**
    /// （不改任何设置也会有这一份文件）；**文件在就一个字节都不写**，所以它不是"每次启动重写一遍
    /// 设置"。
    ///
    /// **它也不是那个字段的 setter**：没有参数，调用方指定不了任何值（ADR-0021 第 4 节仍成立）。
    bool normalize();

private:
    Settings() = default;
    ~Settings();
    Settings(const Settings &) = delete;
    Settings &operator=(const Settings &) = delete;

    /// 确保快照与当前读句柄对应（句柄缺失/路径变了/`reload()` 置过假 → 重建并装配）。
    /// **不主动比指纹**：外部改动一律经 `reload()` 进来，见文件头。
    void refresh();

    /// 确保读句柄就绪。读句柄缺失或指向的路径变了（`setDataStoragePath` 之后）时重建，
    /// 并把快照置为「与句柄不对应」。
    void ensureReadHandle();

    /// 用读句柄跑一段代码（调用前会确保句柄就绪）。
    template <typename Fn>
    void withReadHandle(Fn &&body);

    /// 开一个**临时**写句柄：成功时把快照就地重装配（Rust 侧落盘后已对齐磁盘，
    /// 不需要第二次文件读）。
    /// `countWrite=false` 只给 `normalize()`：文件已存在时它一个字节都不写，不该计入
    /// `writeCount()`（那是「真的改了一个字段」的计数，不是「开过一次写句柄」）。
    template <typename Fn>
    bool withWriteHandle(Fn &&body, bool countWrite = true);

    /// 挂起中的提示音预览（见 `previewSounds`）。`pending=false` 时其余字段无意义。
    struct PendingSounds
    {
        bool pending = false;
        bool enabled = true;
        int volume = 80;
        QString timerPresetName;
    };
    /// 挂起中的白噪声预览（整份 states 文本，见 `previewWhiteNoise`）。
    struct PendingWhiteNoise
    {
        bool pending = false;
        bool enabled = false;
        QString statesText;
    };

    /// settings.json 的路径（`filePath()` 的实现；模块内用这个私有别名）。
    /// 有 provider 时用它（测试注入），否则用默认的 `%APPDATA%/积微/settings.json`。
    static QString settingsPath();
    /// 通知所有登记者（写成功后调用；owner 已销毁的条目顺手清掉）。
    void notifyChanged();

    /// 读侧常驻句柄（`reload()` 后由 `refresh()` 重建）。
    jiwei_settings_handle *m_readHandle = nullptr;
    /// 读句柄当前指向的路径（`setDataStoragePath` 后与 `settingsPath()` 不一致时重建）。
    QString m_readPath;
    /// 快照是否与当前读句柄对应。句柄重建或 `reload()` 时置假，`refresh()` 据此装配——
    /// 不能用"句柄是不是这次刚建的"推断：句柄可能被字符串访问器等其它入口先建好，
    /// 那样 refresh() 会跳过装配，快照永远停在默认值。
    bool m_snapshotValid = false;
    AppSettings m_snapshot;
    /// 快照修订号（见 revision()）：每次 `refresh()` 真的重装快照 +1。
    quint64 m_revision = 0;

    /// 挂起中的预览（一次拖动只落盘最后那一格，见 `previewSounds`）。
    PendingSounds m_pendingSounds;
    PendingWhiteNoise m_pendingWhiteNoise;

    /// 成功写完一个设置字段的累计次数（`withWriteHandle` 里 body 成功 +1；`normalize()`
    /// 文件已存在那种空跑不计）。它只服务单测与探针的「一次拖动写了几次」，生产路径不读它。
    qint64 m_writeCount = 0;

    /// 写完一次设置后的回调（见 `onChanged`）。owner 用 QPointer 记：对象销毁后自动置空，
    /// 通知时顺手注销——所以这里既不需要 QObject 基类，也不需要 moc。
    struct ChangeCallback
    {
        QPointer<QObject> owner;
        std::function<void(const QString &path)> callback;
    };
    QVector<ChangeCallback> m_changeCallbacks;
};

} // namespace jiwei
