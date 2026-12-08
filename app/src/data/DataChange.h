// 数据文件变更检测：goals.json / sessions.json / settings.json「变了吗」的**唯一口径**。
//
// 此前这件事在本工程里有三份互不相同的实现，刷新行为因此分成四档：
//   1. Rust `settings_stamp()`（lib.rs:192）：mtime 纳秒 + size + 内容哈希，只覆盖 settings.json；
//   2. `TimelineWindow::dataStamp()`：毫秒 mtime + size，**只看 goals.json**；
//   3. `ReportWindow::dataStamp()`：两文件 lastModified 取较新者，无 size、无哈希，
//      靠自己那套 QFileSystemWatcher + 300ms 去抖推。
// 后两份对 `GLOSSARY.md`「令牌/指纹」点名要兜住的情况（NTFS 100ns 时间粒度内连写两次）
// 是**静默漏报**的：同一刻度内 mtime 与 size 都不变，只靠文件属性就会漏掉一次外部改动。
//
// 于是本模块把口径收成一处：**mtime + size + 内容哈希**（内容相同就是没变，与时间戳
// 粒度无关）。哈希用 FNV-1a 64，与 Rust 侧 `settings_stamp()` 同一档，只用来判
// 「一样不一样」、不做安全用途。
//
// **成本不是常数**：`goals.json` 带着全部时间线条目与附件路径，不是"几百字节到几十 KB"。
// 实测 2 万条（约 6.9 MB）一次 `stampOf` ≈ 8–9 ms（`readAll` 2 ms + FNV-1a 6 ms）。
// 这笔钱按文件大小线性增长，而且**空转也要付**（"什么都没变"也必须读内容，否则兜不住同一
// 刻度连写两次）——所以它跑在工作线程（ADR-0071），GUI 线程那一拍只派活。
//
// 但"每秒都读一遍"仍然是白付：文件没变时，这一拍本来就不需要算指纹。于是从 ADR-0076 起
// 多了一层**事件闸门**：QFileSystemWatcher（每个父目录 + 每个已存在的文件）只负责把
// "可能有东西变了"标成脏；脏了才 `pollAsync()`，**判据仍是下面的 mtime + size + 内容哈希**。
// 事件源不可用（目录不在 / 平台不支持 / 订阅丢失）时**回落成 1s 轮询**（fail-open），
// 所以事件从来不是判据，只决定"什么时候去算判据"。
//
// 从候选 12 起，闸门还记**是哪一份文件**报了事件（`fileChanged(path)`）：这一拍只对
// "有事件的 + 只有目录事件/订阅丢失/1s 回落" 全量 `stampOf()`；其余文件先比 mtime + size，
// 和上次 `m_seen` 一样就复用旧哈希，不再 `readAll()`。这仍然是 ADR-0076 的"事件只是闸门"：
// 没事件的文件若 stat 变了照样会读；只有目录事件、订阅丢失、1s 回落仍把整份清单交给
// `stampOf()`，所以漏读的方向永远是多读，不是漏报。`stampOf()` 本身的口径一个字没改。
// （Windows 的目录通知也会因普通内容写入触发，所以"目录事件 + 同一轮文件事件"不整份读；
// 见 `onDirtyTimeout()` 的注释与探针数字。）
//
// 三个层次，刻意分开：
//   - `stampOf()` / `changedPaths()`：**纯函数**（只碰文件系统，不碰 Qt 对象、不碰时钟），
//     测试直接调它们，给一个临时目录就能覆盖「同一刻度重写」这类边界；
//   - `Watcher::changed()`：同步入口，当场读内容并哈希（测试 / 探针用）；
//   - `Watcher::pollAsync()`：生产定时器走这条——GUI 线程只复制路径清单并派活，内容读取与
//     哈希在工作线程（`QtConcurrent`），算完回到 GUI 线程用**同一段** `applyStamps()` 比对
//     （ADR-0071）。它不是单例：谁要通知就自己持有一个（目前只有 AppContext 那个）。
//
// 三条**约束**（设计时确认，改动前先读这三条）：
//   1. 数据文件有三个写入者——本进程、早期实现客户端、同一程序的另一个实例。所以
//      「我写过一次」不能当成「不用再看文件」；唯一的判据是文件本身。
//   2. 数据目录可在运行中切换（设置页改存储路径），所以路径必须能重设（`setPaths()`），
//      不能在构造时记死。
//   3. 监视器只回答「变了吗」，不负责取数：读什么、怎么读仍是各页面自己的事
//      （对应 ADR-0001「不做常驻缓存」）。
#pragma once

#include <QByteArray>
#include <QFutureWatcher>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QFileSystemWatcher;
class QTimer;

namespace jiwei
{

/// 一个数据文件的指纹。`operator==` 就是「没变」的判据。
///
/// `exists=false`（文件不存在）时其余字段是哨兵值：这样文件**首次出现**也一定判定为
/// 「变了」，而不是与某个默认值撞成相等。
struct DataStamp
{
    bool exists = false;
    qint64 modifiedMs = 0;
    qint64 size = 0;
    QByteArray hash;

    bool operator==(const DataStamp &other) const
    {
        return exists == other.exists && modifiedMs == other.modifiedMs && size == other.size
            && hash == other.hash;
    }
    bool operator!=(const DataStamp &other) const { return !(*this == other); }
};

/// 一组数据文件（数据目录可切换，所以每次都用路径算，不缓存目录本身）。
struct DataPaths
{
    QString goals;
    QString sessions;
    QString settings;
    /// alarms.json（ADR-0074：只让 AlarmRepository 对它的变化反应）。
    QString alarms;
};

/// 单个文件的指纹（文件不存在 → `exists=false` 的哨兵）。
DataStamp stampOf(const QString &path);

/// 逐文件比对：返回清单里**任何**一个指纹变了的文件路径（顺序与输入一致）。
/// `seen` 是跨调用的「上次看到的指纹」表，命中变化的项会被就地更新，没变的项保持原样。
QVector<QString> changedPaths(const QStringList &paths, QHash<QString, DataStamp> &seen);

/// 这份变化清单里有没有 `reads` 里的文件？——读者用它回答「这次变化关我什么事」：
/// 目标页只读 goals.json、统计只读 sessions + goals、设置桥只读 settings.json。
/// 空 `reads` = 什么都不读（恒 false）；空路径条目忽略（与 `Watcher` 的清单一致）。
bool anyPathChanged(const QVector<QString> &changed, const QStringList &reads);

/// 算一个文件的指纹。默认就是 `stampOf`；测试/探针可注入一个"先算再等"的实现，
/// 用来证明它跑在工作线程、而 GUI 线程没有停在它上面。
using StampFunction = std::function<DataStamp(const QString &)>;

/// 变更监视器：**事件只做闸门，指纹仍是判据**（ADR-0076），变了就发一次 `dataChanged()`。
///
/// 事件源是**一个** `QFileSystemWatcher`：看每个被监视文件的父目录（创建 / 删除 / 改名 /
/// 删除后重建）**与**文件本身（把 Windows 上的目录通知位提升到含 `LAST_WRITE/SIZE`，
/// 普通内容写入才有通知）。文件事件记下路径；目录事件只在**同一轮没有文件事件**时记
/// "这轮全量"（Windows 的目录通知也会因普通内容写入触发，见 `onDirtyTimeout()`）。
/// 100ms 去抖后仍走 `pollAsync()` 算指纹；事件源不可用（目录不存在 / 平台不支持 /
/// 运行中订阅丢失）时
/// **回落成 1s 轮询**，所以不会因为"没收到事件"漏掉变更。`changedPaths()` /
/// `applyStamps()` 的判据没有第二份。
///
/// **线程（ADR-0071）**：定时器那一拍只做派活——GUI 线程不读文件内容、不算哈希。
/// 内容读取 + FNV 在 `QtConcurrent` 的工作线程里，算完经 `QFutureWatcher` 回到 GUI 线程，
/// 用与 `changedPaths()` 共用的 `applyStamps()` 比对。`changed()` 仍是同步入口（测试/探针），
/// 生产路径不再走它。
class Watcher : public QObject
{
    Q_OBJECT

public:
    explicit Watcher(QObject *parent = nullptr);

    /// 注入「算指纹」那一步（只作用于 `pollAsync()` 的工作线程；`changed()` / `rebase()`
    /// 是同步入口，仍走 `stampOf`）。测试用：一个会阻塞的实现就能量出"GUI 没有被挡住"。
    explicit Watcher(StampFunction stamp, QObject *parent = nullptr);
    ~Watcher() override;

    /// 设定要看的文件（空路径忽略）。同时把当前指纹记为基线，所以紧接着的 `changed()`
    /// 返回 false——「刚设好」不该被当成「文件变了」。
    void setPaths(const DataPaths &paths);

    /// 当前监视的文件清单。
    QStringList paths() const;

    /// **同步**查一次（测试 / 探针）：当场读三个文件的内容并哈希，有变化则更新基线、
    /// 发 `dataChanged()` 并返回 true。生产定时器走 `pollAsync()`，不在这里阻塞。
    /// 调用它也会让在飞的那一轮异步结果作废（基线已经推进到"现在"）。
    bool changed();

    /// **异步**查一次（生产定时器走这条）：GUI 线程只复制路径清单 + `setFuture`；
    /// 内容读取与哈希在工作线程，完成后回到 GUI 线程比对并发信号。
    /// 已有一轮在跑 → 返回 false（这一拍跳过，下一拍再看；不排队、不叠任务）。
    bool pollAsync();

    /// 此刻是否有一轮异步指纹在跑（测试 / 探针用）。
    bool isPolling() const;

    /// 最近一轮工作线程里"读 + 哈希"的耗时（µs；还没跑过 = 0）。ADR-0071 的数就报它。
    qint64 lastHashMicros() const;

    /// 事件闸门此刻是否在用（false = 已回落成 1s 轮询）。测试 / 探针用。
    bool eventGateActive() const;

    /// 本对象至今真正算过多少次指纹（`stampOf` 的调用次数，含 `setPaths()` / `rebase()`）。
    /// 空闲验收就看它：闸门健康时 60s 不长。**只对 mtime+size 未变而复用旧哈希的文件不计数**
    /// （那一份没有 `stampOf`，只有一次 `QFileInfo`）。
    quint64 stampCount() const;

    /// 某个被监视文件至今真正 `readAll()` + FNV 过几次（候选 12 的判据）。
    ///
    /// 覆盖 `changed()` / `pollAsync()` / `rebase()`：只有内容读取成功才 +1；
    /// "mtime + size 没变、复用 `m_seen` 里的旧哈希"与"已知指纹 rebase"都是 0。
    /// 空路径 / 不在监视清单里 → 0。
    quint64 readCount(const QString &path) const;

    /// 最近一轮异步指纹里**真正跑了 `stampOf`** 的份数（候选 12 探针用）。
    int lastPollStamps() const { return m_lastPollStamps; }
    /// 最近一轮异步指纹里**靠 mtime+size 命中、复用旧哈希**的份数（省掉的 `readAll`）。
    int lastPollReuses() const { return m_lastPollReuses; }

    /// 事件闸门收到过多少次文件事件 / 目录事件（候选 12 探针：区分"定向"与"整份"）。
    quint64 fileEventCount() const { return m_fileEvents; }
    quint64 directoryEventCount() const { return m_directoryEvents; }

    /// 某个被监视文件的**内容指纹**（FNV-1a 64 小写十六进制），取自最近一次
    /// `stampOf()` 的结果；文件不在监视清单里、或文件不存在/读不出来时返回空。
    ///
    /// 这是给「Rust 读快照」用的（ADR-0151）：读者把最近一次的指纹交给核心，
    /// 核心按 `(路径, 指纹)` 复用解析结果，不必为了拿指纹再读一遍 5 MB。**它不推进
    /// 基线、不读盘**，所以调用它不会改变「变了吗」的判据；真正的判据仍是
    /// `changed()` / `pollAsync()`（ADR-0008 / 0076）。
    QByteArray contentStamp(const QString &path) const;

    /// 把**当前**指纹记为基线、不发信号：本进程自己刚写完某个被监视文件时用
    /// （`Settings::changed` → 这里），否则下一次检查会把自己写的那次报成外部改动。
    /// 在飞的那一轮异步结果同时作废——它是按旧基线算的。
    ///
    /// 这一份是**全部**被监视文件的基线（`setPaths()` 用它）；自己写某一份时改用下面那条。
    void rebase();

    /// 只重算**这一份**文件的基线（ADR-0085）：本进程刚写完 settings.json 时，不该为了
    /// 对齐它而把 goals.json（2 万条 / 6.9 MB）也整份重读重哈希——那件事与这次写无关。
    /// 判据仍是同一个 `stampOf()`（mtime + size + 内容哈希），"事件只是闸门"的语义不变。
    /// 路径不在监视清单里 → 什么都不做（调用方写的是别的文件）。
    ///
    /// 与无参版本的一处差别：**不清脏标记**。只对齐了一份，清掉脏标记可能把同一窗口里
    /// 别处的真实变化一起吞掉；留着它最多让下一拍工作线程再比对一轮（GUI 线程不重读）。
    void rebase(const QString &path);

    /// 已知内容指纹的 `rebase(path)`（架构审查候选 10）：本进程**刚写完**这份文件，
    /// 写会话已经对写出的字节算过 FNV-1a 64（ADR-0151 的 `Edit::lastSavedStamp()`）。
    /// 这里只做一次 `QFileInfo`（mtime + size），内容哈希直接用调用点给的那一份——
    /// 不再 `readAll()` + FNV。
    ///
    /// 语义与 `rebase(path)` **完全相同**：只对齐这一份、推进 generation、让在飞的异步
    /// 结果作废、**不清脏标记**。不同的只是"内容哈希从哪来"；判据仍是 `DataStamp`
    /// （mtime + size + 内容哈希），异步 poll 仍是最终判据。
    ///
    /// **对错了也不会吞掉外部改动**：写会话给的哈希是"写出的那些字节"的；这里配的是
    /// **此刻**的 mtime/size。若两者之间还有别的写入者改过文件，下一拍算出的哈希会对不上，
    /// 最多多报一次变化（而不是漏报）。
    ///
    /// 指纹为空、不是 FNV-1a 64 的小写十六进制（1–16 位）、或文件此刻不存在/拿不到
    /// `QFileInfo` 时**回落**到 `rebase(path)`：宁可多读一次盘，也不能把一个猜的值记成基线。
    void rebase(const QString &path, const QByteArray &knownContentHash);

    /// 最近一次 `rebase()` / `rebase(path)` 重算了几份指纹（测试 / 探针用）。
    int lastRebaseStamps() const { return m_lastRebaseStamps; }
    /// 最近一次 rebase **真正读了几份文件内容**（`readAll` + FNV）：已知指纹那条是 0，
    /// 旧路每份文件 1（不存在/读不出的那份不产生读取）。探针用它区分"只 stat"与
    /// "读回来重算"（候选 10 的判据）。
    int lastRebaseReads() const { return m_lastRebaseReads; }
    /// 最近一次 `rebase()` / `rebase(path)` 的读 + 哈希耗时（µs；还没跑过 = 0）。
    qint64 lastRebaseMicros() const { return m_lastRebaseMicros; }

    /// 广播一次"读者手上的东西**过期了**"，**不比对指纹**：给"不是文件变了、但读的人必须重取"
    /// 的那一件事用——目前只有**数据目录切换**（`AppContext::applyDataPath`）：被监视的三个文件
    /// 整个换了一批（`setPaths()` 刚把基线对齐到新目录），各窗口手上的行却还指着旧目录里的文件。
    ///
    /// 名字刻意不叫 `notifyChanged`：**什么都没"变"**（指纹比对会说"没变"，见 `rebase()`），
    /// 变的是"读者手上那份还指着谁"。它与 `changed()` 的分工：`changed()` 答"文件变了没有"
    /// （判据在文件本身），这一条是调用方**已经知道**该重取时的一脚。两者对读者要做的事是同一件：
    /// 重取（所以发的是同一个 `dataChanged()`）。
    void notifyStale();

    /// 起停检查（默认开、1000ms）：闸门健康时这一拍只查订阅，回落时才是轮询。
    void setInterval(int milliseconds);
    int interval() const;
    void start();
    void stop();
    bool isRunning() const;

    /// 进程退出前把事件闸门（QFileSystemWatcher）**在事件循环还活着时**拆掉。
    ///
    /// Qt 的 Windows 文件监视器每条被监视目录有一个自己的线程；它的析构要
    /// `stop()` + `wait()`。等 `exec()` 已经返回、QApplication 进入收尾时再拆，
    /// 某些情况下（实测：板窗里解码过视频之后）这个 wait 会一直等不到退出信号，
    /// 进程就卡在关闭上。`QCoreApplication::aboutToQuit` 是在 `exit()` 里、事件循环
    /// 真正停下**之前**发出的，所以 AppContext 把它接到这里。幂等。
    void prepareForShutdown();

signals:
    /// 被监视文件里**任意一个**变了（内容哈希不同）。同一次变化只发一次。
    ///
    /// **粗粒度**：只回答"有变化"，不回答"哪份文件"。生产读者应当优先用
    /// `dataChangedPaths()` + `anyPathChanged()`（ADR-0074）；这条留给测试与"只要知道
    /// 有变化"的读者。
    void dataChanged();
    /// 同一次变化的**文件清单**（顺序与监视清单一致；`notifyStale()` 时是全部被监视文件）。
    ///
    /// 给"只关心其中一个文件"的读者用（时间线只关心 goals.json）：`dataChanged()` 保持原样，
    /// 既有订阅者一个都不用改。
    void dataChangedPaths(const QVector<QString> &paths);

private:
    /// 工作线程交回来的东西：指纹 + 这一段花了多久（只服务 ADR/探针的数字）。
    struct HashResult
    {
        QVector<DataStamp> stamps;
        /// 与 `stamps` 同序：这一份是否真的 `readAll()` 成功过（探针计数用）。
        QVector<bool> reads;
        qint64 micros = 0;
        quint64 stampCount = 0;
        int stamped = 0;
        int reused = 0;
    };

    void onHashesFinished();
    /// 1s 定时器：闸门健康时只检查订阅还在不在（不 stat、不读文件）；回落时就是轮询。
    void onTick();
    /// 事件去抖到期：脏了才派活（`pollAsync()`），并顺手补回丢失的订阅。
    void onDirtyTimeout();
    /// 文件事件：记住是哪一份变了；目录事件：只置脏（没有文件路径 → 这一轮整份清单都算）。
    /// 两者都只置脏 + 起一根 100ms 单发去抖，判据仍在工作线程。
    void markDirtyFile(const QString &path);
    void markDirtyDirectory();
    /// 派一轮异步指纹：`allFiles=true` 时整份清单都 `stampOf()`（回落 / 目录事件）；
    /// 否则只对 `dirtyFiles` 全量，其余文件先比 mtime+size，一样就复用旧哈希。
    bool dispatchPoll(bool allFiles, const QSet<QString> &dirtyFiles);
    /// 建立/拆除事件闸门。失败返回 false（调用方保持 1s 轮询）。
    bool enableEventGate();
    /// 运行中补订阅（文件删除后重建 / 目录短暂消失）。返回 false = 闸门已不可用。
    bool repairEventGate();
    void disableEventGate();
    void clearDirty();

    DataPaths m_paths;
    QList<QString> m_watched;
    /// 被监视文件所在的父目录（去重；事件源只按目录挂一次）。
    QStringList m_eventDirs;
    QHash<QString, DataStamp> m_seen;
    QTimer *m_timer = nullptr;
    /// 事件去抖（单发）：连写几次只算一轮。
    QTimer *m_dirtyTimer = nullptr;
    QFileSystemWatcher *m_events = nullptr;
    /// 事件闸门健康。false = 今天的 1s 轮询，语义与 ADR-0008/0071 完全一致。
    bool m_eventGate = false;
    /// 有事件到达、还没被一次指纹比对消费。
    bool m_dirty = false;
    /// 这一轮**明确报了事件**的文件（`fileChanged` 的 path）。
    /// 空 = 没有文件路径（目录事件 / 换目录缝隙 / 闸门回落）：这一轮整份清单都算。
    QSet<QString> m_dirtyFiles;

    StampFunction m_stamp;
    QFutureWatcher<HashResult> m_hashes;
    /// 一轮异步指纹在飞（从 setFuture 到 finished，包括 finished 事件还没被处理的那一小段）。
    /// 用它做"这一拍跳过"，而不是 `isRunning()`：后者在 finished 事件排队时已经是 false，
    /// 那时再 setFuture 会让那个事件读到**新一轮**的 future（`result()` 会阻塞 GUI 线程）。
    bool m_jobActive = false;
    /// 基线版本：`rebase()` / `changed()` 推进它；异步结果带回派活时的版本，对不上就丢弃。
    quint64 m_generation = 0;
    quint64 m_pendingGeneration = 0;
    /// 派活时的路径清单（结果回来时按这个顺序记每份文件的读取次数）。
    QStringList m_pendingPaths;
    qint64 m_lastHashMicros = 0;
    quint64 m_stampCount = 0;
    /// 每个被监视文件至今真正 `readAll()` + FNV 的次数（候选 12 探针）。
    QHash<QString, quint64> m_readCounts;
    int m_lastPollStamps = 0;
    int m_lastPollReuses = 0;
    quint64 m_fileEvents = 0;
    quint64 m_directoryEvents = 0;
    int m_lastRebaseStamps = 0;
    /// 最近一次 rebase（任一条入口）真正做过的 `readAll` + FNV 份数（探针用）。
    int m_lastRebaseReads = 0;
    qint64 m_lastRebaseMicros = 0;
    /// `prepareForShutdown()` 只做一次（析构里会再调一次）。
    bool m_shutdownPrepared = false;
};

} // namespace jiwei
