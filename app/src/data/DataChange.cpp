#include "data/DataChange.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

namespace jiwei
{

namespace
{
/// 事件去抖：连写/连删几次只算一轮指纹。100ms 远小于旧的 1s 轮询延迟，
/// 又足以把"复制一份文件"这种多次通知并进同一拍。
constexpr int kDirtyDelayMs = 100;

/// 内容哈希：FNV-1a 64，与 Rust 侧 `settings_stamp()` 同一档（只用来判"一样不一样"，
/// 不做安全用途）。不用 QCryptographicHash：SHA-256 在这里没有额外收益，而且会让
/// 同一件事在两侧又出现两种哈希口径——这一轮要消灭的正是"同一口径多份实现"。
QByteArray contentHash(const QByteArray &bytes)
{
    quint64 hash = 0xcbf29ce484222325ULL;
    for (const char byte : bytes) {
        hash ^= quint64(static_cast<unsigned char>(byte));
        hash *= 0x100000001b3ULL;
    }
    return QByteArray::number(hash, 16);
}

/// 拿一批**已经算好的**指纹与基线比对。同步的 `changedPaths()` 与异步的
/// `Watcher::onHashesFinished()` 共用这一段：两边各写一遍就会漂移，
/// 而"同一次变化只报一次 / 第一次见只记基线"正是这个模块存在的理由。
QVector<QString> applyStamps(const QStringList &paths, const QVector<DataStamp> &stamps,
                             QHash<QString, DataStamp> &seen)
{
    QVector<QString> changed;
    if (paths.size() != stamps.size()) {
        // 清单与指纹不是一批（例如派活之后 `setPaths()` 改过）：整批作废，不猜。
        return changed;
    }
    for (int i = 0; i < paths.size(); ++i) {
        const QString &path = paths.at(i);
        if (path.isEmpty()) {
            continue;
        }
        const DataStamp &current = stamps.at(i);
        const auto it = seen.constFind(path);
        if (it == seen.constEnd()) {
            // 第一次见：记基线，不算变化（否则「刚开始监视」会被当成「文件变了」）。
            seen.insert(path, current);
            continue;
        }
        if (it.value() != current) {
            seen.insert(path, current);
            changed.append(path);
        }
    }
    return changed;
}

/// 只取文件属性、不读内容：`stampOf()` 的第一步，也是候选 12 的"先比 mtime + size"。
/// 与 `stampOf()` 用同一个 `QFileInfo` 取值口径（同一时间源、同一 size），否则复用判断会漂移。
DataStamp statOfPath(const QString &path)
{
    DataStamp stamp;
    if (path.isEmpty()) {
        return stamp;
    }
    const QFileInfo info(path);
    if (!info.isFile()) {
        // 不存在（或路径空）→ 哨兵：文件首次出现时一定判为「变了」。
        return stamp;
    }
    stamp.exists = true;
    // UTC 时间戳，避免与本地时区/夏令时耦合。
    stamp.modifiedMs = info.fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch();
    stamp.size = info.size();
    return stamp;
}

/// `stampOf()` 的实体：多一个"这次真的读内容了吗"的出口，只服务 `rebase()` 的探针计数
/// （候选 10：已知指纹那条应当读到 0 次 `readAll`）。判定口径一个字都不改。
DataStamp stampOfImpl(const QString &path, bool *contentRead)
{
    if (contentRead != nullptr) {
        *contentRead = false;
    }
    DataStamp stamp = statOfPath(path);
    if (!stamp.exists) {
        return stamp;
    }

    // 内容哈希：兜住「同一时间戳刻度内连写两次」（mtime 与 size 都可能不变）。
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        stamp.hash = contentHash(file.readAll());
        if (contentRead != nullptr) {
            *contentRead = true;
        }
    }
    return stamp;
}

/// 写会话给的指纹是不是本模块认识的形状：FNV-1a 64 的**小写十六进制、无前导零**
/// （`QByteArray::number(hash, 16)` 与 Rust `format!("{hash:x}")` 都是这个格式）。
/// 空串 / 大写 / 别的哈希 / 超过 16 位一律不认——调用方回落旧路，不按猜的值记基线。
bool isKnownContentHash(const QByteArray &hash)
{
    if (hash.isEmpty() || hash.size() > 16) {
        return false;
    }
    for (const char c : hash) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}
} // namespace

DataStamp stampOf(const QString &path)
{
    return stampOfImpl(path, nullptr);
}

QVector<QString> changedPaths(const QStringList &paths, QHash<QString, DataStamp> &seen)
{
    QVector<DataStamp> stamps;
    stamps.reserve(paths.size());
    for (const QString &path : paths) {
        stamps.append(path.isEmpty() ? DataStamp{} : stampOf(path));
    }
    return applyStamps(paths, stamps, seen);
}

bool anyPathChanged(const QVector<QString> &changed, const QStringList &reads)
{
    for (const QString &path : reads) {
        if (!path.isEmpty() && changed.contains(path)) {
            return true;
        }
    }
    return false;
}

Watcher::Watcher(QObject *parent) : Watcher(StampFunction{}, parent) {}

Watcher::Watcher(StampFunction stamp, QObject *parent)
    : QObject(parent)
    , m_stamp(std::move(stamp))
{
    if (!m_stamp) {
        m_stamp = [](const QString &path) { return stampOf(path); };
    }
    m_timer = new QTimer(this);
    m_timer->setInterval(1000);
    // 生产路径：定时器只派活，内容读取与哈希不在 GUI 线程（ADR-0071）。
    // 事件闸门健康时它退化成"订阅健康检查"（见 `onTick()`）。
    connect(m_timer, &QTimer::timeout, this, &Watcher::onTick);

    // 事件只做闸门（ADR-0076）：到达即置脏，100ms 后仍由 `pollAsync()` 算指纹。
    m_dirtyTimer = new QTimer(this);
    m_dirtyTimer->setSingleShot(true);
    m_dirtyTimer->setInterval(kDirtyDelayMs);
    connect(m_dirtyTimer, &QTimer::timeout, this, &Watcher::onDirtyTimeout);

    m_events = new QFileSystemWatcher(this);
    // 文件事件带上路径：这一拍只需要对它全量 `stampOf()`；目录事件只说明"可能有文件
    // 出现/消失/改名"，这一轮整份清单都算（fail-open）。
    connect(m_events, &QFileSystemWatcher::fileChanged, this,
            [this](const QString &path) { markDirtyFile(path); });
    connect(m_events, &QFileSystemWatcher::directoryChanged, this,
            [this](const QString &) { markDirtyDirectory(); });

    connect(&m_hashes, &QFutureWatcher<HashResult>::finished, this,
            &Watcher::onHashesFinished);
}

Watcher::~Watcher()
{
    if (!m_shutdownPrepared && m_events != nullptr) {
        // 只有没走 `prepareForShutdown()` 的路径（单测直接析构 Watcher）才在这里删；
        // 应用退出走 aboutToQuit，那里必须把监视器留给进程收尾（见下）。
        delete m_events;
        m_events = nullptr;
    }
    delete m_dirtyTimer;
    m_dirtyTimer = nullptr;
    delete m_timer;
    m_timer = nullptr;
}

void Watcher::prepareForShutdown()
{
    if (m_shutdownPrepared) {
        return;
    }
    m_shutdownPrepared = true;
    stop();
    if (m_hashes.isRunning()) {
        // 不为一个可能卡住的指纹任务拖住退出；结果已经不需要了，进程会直接结束。
        m_hashes.cancel();
    }
    if (m_events != nullptr) {
        // **不在这里 delete**：Windows 的 QFileSystemWatcher 引擎每条被监视目录有一个
        // 自己的线程，析构里 `stop()` + 无参 `wait()`。等 `QApplication` 开始收尾时再拆，
        // 实测在板窗解码过视频之后这个 wait 会一直等不到退出信号，进程就卡在关闭上
        // （关掉分析板后再关程序即复现）。aboutToQuit 是事件循环真正停下**之前**发出的，
        // 此时把监视器从 Watcher 上摘下来、留给进程退出时由系统收回，比为一个后台线程
        // 冻住界面安全。它只在进程退出时发生一次。
        m_events->setParent(nullptr);
        m_events = nullptr;
    }
}

void Watcher::setPaths(const DataPaths &paths)
{
    m_paths = paths;
    m_watched.clear();
    const QStringList candidates = {m_paths.goals, m_paths.sessions, m_paths.settings,
                                    m_paths.alarms};
    for (const QString &path : candidates) {
        if (!path.isEmpty() && !m_watched.contains(path)) {
            m_watched.append(path);
        }
    }

    // 目录清单只在这里算一次（同一目录里的两个文件只挂一个目录项）。
    m_eventDirs.clear();
    for (const QString &path : m_watched) {
        const QString dir = QFileInfo(path).absolutePath();
        if (!dir.isEmpty() && !m_eventDirs.contains(dir)) {
            m_eventDirs.append(dir);
        }
    }

    // 先把旧目录的订阅摘掉（换目录后旧目录的事件与这里无关）。
    disableEventGate();

    // 重设路径即重设基线：紧接着的检查不该说「变了」。
    rebase();

    // 事件源建不起来（目录还不存在 / 平台不支持 / 文件不可读）就保持 1s 轮询：
    // 宁可多读，也不能因为"没收到事件"漏掉变更（fail-open）。
    if (!m_watched.isEmpty()) {
        enableEventGate();
        // 运行中换目录时，"重建订阅"的缝隙里可能刚好有一次外部写入；补一拍把窗口关掉。
        // 启动时还没有起跳（`isRunning()` 为假），不在这里多读一遍。
        if (m_eventGate && m_timer->isActive()) {
            // 缝隙里可能有一次外部写入：这一拍没有文件路径 → 整份清单都算。
            m_dirty = true;
            m_dirtyFiles.clear();
            m_dirtyTimer->start();
        }
    }
}

QStringList Watcher::paths() const
{
    return m_watched;
}

bool Watcher::changed()
{
    if (m_watched.isEmpty()) {
        return false;
    }
    // 这条会把基线推进到"现在"：在飞的那一轮结果是按旧基线算的，丢弃。
    ++m_generation;
    clearDirty(); // 已经当场读过，之前攒下的事件不再需要单独补一拍
    // 与 `changedPaths()` 同一段 `applyStamps()`；多一步只为把"哪份真的读了"记进探针计数。
    QVector<DataStamp> stamps;
    stamps.reserve(m_watched.size());
    for (const QString &path : m_watched) {
        bool read = false;
        stamps.append(stampOfImpl(path, &read));
        if (read) {
            ++m_readCounts[path];
        }
    }
    const QVector<QString> changed = applyStamps(m_watched, stamps, m_seen);
    m_stampCount += quint64(m_watched.size());
    if (changed.isEmpty()) {
        return false;
    }
    emit dataChangedPaths(changed);
    emit dataChanged();
    return true;
}

bool Watcher::pollAsync()
{
    // 公开入口是"整份清单都算"：测试 / 探针直接调用它，语义与候选 12 之前完全一致。
    // 生产路径的定向轮询走 `dispatchPoll(false, m_dirtyFiles)`（见 `onDirtyTimeout()`）。
    return dispatchPoll(true, {});
}

bool Watcher::dispatchPoll(bool allFiles, const QSet<QString> &dirtyFiles)
{
    // 只在 GUI 线程调用（定时器就是 GUI 线程）；缓存与基线都不加锁，见 ADR-0071。
    if (m_watched.isEmpty() || m_jobActive) {
        return false; // 这一拍跳过：不排队、不叠任务
    }
    // 工作线程只拿到**值**（路径清单 + 算指纹的函数副本 + 基线快照），不碰 `this`。
    const QStringList paths = m_watched;
    const StampFunction stamp = m_stamp;
    const QHash<QString, DataStamp> baseline = m_seen;
    m_pendingPaths = paths;
    m_pendingGeneration = m_generation;
    m_jobActive = true;
    m_hashes.setFuture(QtConcurrent::run([paths, stamp, baseline, allFiles, dirtyFiles]()
                                             -> HashResult {
        HashResult result;
        QElapsedTimer timer;
        timer.start();
        result.stamps.reserve(paths.size());
        result.reads.reserve(paths.size());
        for (const QString &path : paths) {
            DataStamp current;
            bool read = false;
            // 只有"这一轮没报事件 + 基线里有它"才有资格走 stat 复用；其余一律 `stampOf`。
            if (!allFiles && !dirtyFiles.contains(path)) {
                const auto it = baseline.constFind(path);
                if (it != baseline.constEnd()) {
                    current = statOfPath(path);
                    const DataStamp &previous = it.value();
                    // 上一次“文件在、但没读出来”（hash 为空）不能当可复用的基线：
                    // 那一份依赖下一次读取把哈希补上，宁可多读一次。
                    const bool reusableHash = !previous.exists || !previous.hash.isEmpty();
                    if (reusableHash && current.exists == previous.exists
                        && current.modifiedMs == previous.modifiedMs
                        && current.size == previous.size) {
                        // mtime + size 都没动：内容哈希不可能变（同一份指纹的定义），复用。
                        // 真在同一刻度里改过的话，文件事件会把它放进 dirtyFiles，走上面那条。
                        current.hash = previous.hash;
                        ++result.reused;
                    } else {
                        // stat 变了：不能只凭属性下结论，读回来算哈希。
                        current = stamp(path);
                        read = current.exists && !current.hash.isEmpty();
                        ++result.stamped;
                    }
                } else {
                    current = stamp(path);
                    read = current.exists && !current.hash.isEmpty();
                    ++result.stamped;
                }
            } else {
                current = stamp(path);
                read = current.exists && !current.hash.isEmpty();
                ++result.stamped;
            }
            result.stamps.append(current);
            result.reads.append(read);
        }
        result.stampCount = quint64(result.stamped);
        result.micros = timer.nsecsElapsed() / 1000;
        return result;
    }));
    return true;
}

bool Watcher::isPolling() const
{
    return m_jobActive;
}

qint64 Watcher::lastHashMicros() const
{
    return m_lastHashMicros;
}

bool Watcher::eventGateActive() const
{
    return m_eventGate;
}

quint64 Watcher::stampCount() const
{
    return m_stampCount;
}

quint64 Watcher::readCount(const QString &path) const
{
    return m_readCounts.value(path, 0);
}

QByteArray Watcher::contentStamp(const QString &path) const
{
    if (path.isEmpty()) {
        return {};
    }
    const auto it = m_seen.constFind(path);
    return it == m_seen.constEnd() ? QByteArray() : it.value().hash;
}

void Watcher::onHashesFinished()
{
    // 先落地"这一轮结束了"，再去读结果：`result()` 只在这一轮真的 finished 之后调，
    // 所以它不会阻塞 GUI 线程。
    m_jobActive = false;
    const HashResult result = m_hashes.result();
    m_lastHashMicros = result.micros;
    m_lastPollStamps = result.stamped;
    m_lastPollReuses = result.reused;
    // 结果是旧基线也要计数：工作线程确实读了这些文件（探针/验收要的是真读次数）。
    m_stampCount += result.stampCount;
    for (int i = 0; i < result.reads.size() && i < m_pendingPaths.size(); ++i) {
        if (result.reads.at(i)) {
            ++m_readCounts[m_pendingPaths.at(i)];
        }
    }
    if (m_pendingGeneration != m_generation) {
        return; // 期间 `rebase()` / `changed()` 推进过基线：这一份不算
    }
    const QVector<QString> changed = applyStamps(m_watched, result.stamps, m_seen);
    if (changed.isEmpty()) {
        return;
    }
    emit dataChangedPaths(changed);
    emit dataChanged();
}

void Watcher::rebase()
{
    // 基线换了：在飞的异步结果作废（它是按旧基线算的）。
    ++m_generation;
    // 这一下是同步读"现在"，已经覆盖了此前攒下的事件；在途事件到达后会再标脏一次，
    // 但下一次比对看到的是同一份内容，不会误报。
    clearDirty();
    m_seen.clear();
    QElapsedTimer timer;
    timer.start();
    int reads = 0;
    for (const QString &path : m_watched) {
        bool read = false;
        m_seen.insert(path, stampOfImpl(path, &read));
        if (read) {
            ++reads;
            ++m_readCounts[path];
        }
    }
    m_stampCount += quint64(m_watched.size());
    m_lastRebaseStamps = m_watched.size();
    m_lastRebaseReads = reads;
    m_lastRebaseMicros = timer.nsecsElapsed() / 1000;
}

void Watcher::rebase(const QString &path)
{
    if (path.isEmpty() || !m_watched.contains(path)) {
        return; // 不是本监视器盯的文件：没有可对齐的基线
    }
    // 在飞的那一轮仍是按旧基线算的、可能把「自己刚写的那次」报成外部改动 → 整轮作废。
    // 作废之后下一拍会在工作线程里重算（ADR-0071），GUI 线程只重算下面这一份。
    ++m_generation;
    QElapsedTimer timer;
    timer.start();
    bool read = false;
    m_seen.insert(path, stampOfImpl(path, &read));
    if (read) {
        ++m_readCounts[path];
    }
    m_stampCount += 1;
    m_lastRebaseStamps = 1;
    m_lastRebaseReads = read ? 1 : 0;
    m_lastRebaseMicros = timer.nsecsElapsed() / 1000;
}

void Watcher::rebase(const QString &path, const QByteArray &knownContentHash)
{
    if (path.isEmpty() || !m_watched.contains(path)) {
        return; // 不是本监视器盯的文件：没有可对齐的基线
    }
    // 指纹不认识 / 文件此刻不在（写成功之后不该发生，但外部删除可以）：回落旧路。
    // 不猜、不拿一个可能对不上的哈希当基线——宁可多读一次盘。
    if (!isKnownContentHash(knownContentHash)) {
        rebase(path);
        return;
    }
    const QFileInfo info(path);
    if (!info.isFile()) {
        rebase(path);
        return;
    }
    // 与 `rebase(path)` 同一套基线推进；差别只在"内容哈希直接采用写会话那一份"。
    // 在飞的一轮仍按旧基线算 → 同样作废；脏标记同样留着（可能还有别处的真实变化）。
    ++m_generation;
    QElapsedTimer timer;
    timer.start();
    DataStamp stamp;
    stamp.exists = true;
    stamp.modifiedMs = info.fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch();
    stamp.size = info.size();
    stamp.hash = knownContentHash;
    m_seen.insert(path, stamp);
    m_lastRebaseStamps = 1;
    m_lastRebaseReads = 0;
    m_lastRebaseMicros = timer.nsecsElapsed() / 1000;
}

void Watcher::onTick()
{
    if (m_eventGate) {
        // 闸门健康时这一拍**不碰文件**：只看订阅还在不在。目录被删 / 订阅被系统摘掉
        // 时补不回来，就当场回落成轮询，并在这一拍读一次（不能等下一秒）。
        if (repairEventGate()) {
            return;
        }
    }
    pollAsync();
}

void Watcher::onDirtyTimeout()
{
    if (!m_dirty) {
        return;
    }
    if (!m_timer->isActive()) {
        return; // `stop()` 之后不派活；`start()` 时再看 m_dirty
    }
    if (m_jobActive) {
        m_dirtyTimer->start(); // 上一轮还在工作线程里：落地后再读，不叠任务
        return;
    }
    // 先把"文件删了又建"这类订阅补回来（不读盘）；补不回来时 repairEventGate() 已关掉
    // 闸门，下面这一次派活就是回落的第一拍（必须整份读）。
    if (m_eventGate) {
        repairEventGate();
    }
    // 闸门不可用 / 没有文件路径（目录事件 / 换目录缝隙）→ 整份清单（fail-open）；
    // 否则只对报了文件事件的那几份全量，其余先 stat。
    //
    // 为什么"目录事件 + 文件事件"不整份算：Windows 上 Qt 的目录句柄也带 LAST_WRITE/SIZE，
    // 一次普通内容写入会同时来 `fileChanged` 和 1–2 个 `directoryChanged`（本机实测）。
    // 若目录事件一律整份，6.9 MB 的 goals.json 仍会为每次 settings 写被重读，候选 12
    // 的收益为零。这里只把目录事件当"可能有名字出现/消失"：真出现/删除/改名时该文件的
    // stat 会变，照样走 `stampOf()`；文件事件丢失且目录事件是唯一线索时（没有文件事件）
    // 仍整份读。同一刻度内连写由文件事件保证。
    const QSet<QString> dirtyFiles = m_dirtyFiles;
    const bool allFiles = !m_eventGate || dirtyFiles.isEmpty();
    m_dirty = false;
    m_dirtyFiles.clear();
    if (!dispatchPoll(allFiles, dirtyFiles)) {
        // 路径空了 / 还有在飞的一轮：别把这次脏标记吃掉。范围也一起还回去，
        // 否则下一拍会把"本该整份算"降级成定向。
        m_dirty = true;
        m_dirtyFiles.unite(dirtyFiles);
        if (allFiles) {
            m_dirtyFiles.clear(); // 空集就是"整份"，不要把范围误写成定向
        }
    }
}

void Watcher::markDirtyFile(const QString &path)
{
    if (!m_eventGate) {
        return;
    }
    ++m_fileEvents;
    m_dirty = true;
    if (!path.isEmpty()) {
        m_dirtyFiles.insert(path);
    }
    // 拿不到路径时不插入：空集就是"这一轮整份算"。
    // 正在起跳时才排去抖；停了就只留脏标记，`start()` 会补一拍。
    if (m_timer->isActive() && !m_dirtyTimer->isActive()) {
        m_dirtyTimer->start();
    }
}

void Watcher::markDirtyDirectory()
{
    if (!m_eventGate) {
        return;
    }
    ++m_directoryEvents;
    m_dirty = true;
    // 目录事件不带来文件路径；同一轮如果还有 `fileChanged`，dirtyFiles 会非空 → 定向。
    if (m_timer->isActive() && !m_dirtyTimer->isActive()) {
        m_dirtyTimer->start();
    }
}

bool Watcher::enableEventGate()
{
    m_eventGate = false;
    if (m_watched.isEmpty() || m_eventDirs.isEmpty()) {
        return false;
    }
    // 1) 目录：负责创建 / 删除 / 改名 / 删除后重建。
    for (const QString &dir : m_eventDirs) {
        if (!m_events->addPath(dir)) {
            disableEventGate();
            return false;
        }
    }
    // 2) 已存在的文件：Qt 在 Windows 上会因此把父目录句柄的通知位提升到含
    //    FILE_NOTIFY_CHANGE_SIZE / LAST_WRITE——只挂目录时，普通内容写入可能没有通知。
    //    文件暂时不存在不算失败：目录事件会在它出现时再叫我们（`repairEventGate()` 补挂）。
    for (const QString &path : m_watched) {
        if (!QFileInfo(path).isFile()) {
            continue;
        }
        if (!m_events->addPath(path)) {
            disableEventGate();
            return false;
        }
    }
    m_eventGate = true;
    return true;
}

bool Watcher::repairEventGate()
{
    if (!m_eventGate) {
        return false;
    }
    const QStringList dirs = m_events->directories();
    for (const QString &dir : m_eventDirs) {
        if (dirs.contains(dir)) {
            continue;
        }
        if (!m_events->addPath(dir)) {
            disableEventGate();
            return false;
        }
    }
    const QStringList files = m_events->files();
    for (const QString &path : m_watched) {
        if (files.contains(path)) {
            continue;
        }
        // 文件还没出现（删除后重建的中间态）：目录事件会再来一次；
        // 现在 addPath 会失败，但那不是事件源不可用。
        if (!QFileInfo(path).isFile()) {
            continue;
        }
        if (!m_events->addPath(path)) {
            disableEventGate();
            return false;
        }
    }
    return true;
}

void Watcher::disableEventGate()
{
    m_eventGate = false;
    if (m_events != nullptr) {
        const QStringList files = m_events->files();
        const QStringList dirs = m_events->directories();
        if (!files.isEmpty()) {
            m_events->removePaths(files);
        }
        if (!dirs.isEmpty()) {
            m_events->removePaths(dirs);
        }
    }
    clearDirty();
}

void Watcher::clearDirty()
{
    m_dirty = false;
    m_dirtyFiles.clear();
    if (m_dirtyTimer != nullptr) {
        m_dirtyTimer->stop();
    }
}

void Watcher::notifyStale()
{
    // 不比对指纹（"文件变了没有"在这里不是问题：换目录这件事不是文件变化，指纹比对会说"没变"）。
    // 基线已经由 `setPaths()` 对齐到新目录，所以紧接着的检查仍会说"没变"——这一脚只
    // 服务"读者手上的东西过期了"。清单给全部被监视文件：只认某一个文件的读者（时间线）也要重取。
    emit dataChangedPaths(QVector<QString>(m_watched.begin(), m_watched.end()));
    emit dataChanged();
}

void Watcher::setInterval(int milliseconds)
{
    // 只影响**回落轮询**的间隔；闸门健康时事件去抖固定 100ms（kDirtyDelayMs）。
    m_timer->setInterval(qMax(1, milliseconds));
}

int Watcher::interval() const
{
    return m_timer->interval();
}

void Watcher::start()
{
    m_timer->start();
    // 停着的时候收到的事件只留了脏标记：起跳时补一拍。
    if (m_eventGate && m_dirty && !m_dirtyTimer->isActive()) {
        m_dirtyTimer->start();
    }
}

void Watcher::stop()
{
    m_timer->stop();
    if (m_dirtyTimer != nullptr) {
        m_dirtyTimer->stop();
    }
    // 不丢 `m_dirty`：再 `start()` 时补读一次（事件源在停着时仍然只做标记）。
}

bool Watcher::isRunning() const
{
    return m_timer->isActive();
}

} // namespace jiwei
