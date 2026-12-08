// 数据变更令牌的单元测试（app/tests 里第 5 个可测口径）。
//
// 覆盖的是 data/DataChange.h 那条接缝上最容易错、且截图看不出来的判定：
//   - 「同一次变化只报一次」（否则每个窗口会反复重建）
//   - 「内容相同就不算变」（时间戳变了但内容没变时不该触发刷新）
//   - 「文件不存在 / 首次出现 / 被删除」三个边界
//   - **同一时间戳刻度内连写两次**：mtime 与 size 都可能不变，只有内容哈希能兜住；
//     这正是本模块存在的理由（GLOSSARY.md 的「令牌/指纹」）。
//
// 不测定时器的**时钟**：`changed()` 是公开的同步入口，测试直接调它，不依赖时钟；
// 异步路径（ADR-0071）用 `pollAsync()` + 注入的"会阻塞的算指纹函数"测——
// 它证明内容读取 + 哈希跑在工作线程，GUI 线程只负责派活与比对。
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QWaitCondition>
#include <QtTest>

#include <atomic>
#include <memory>

#include "data/DataChange.h"

using namespace jiwei;

namespace
{
/// 写文件；`flush` 后立刻返回，mtime 由文件系统决定。
bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    const qint64 written = file.write(bytes);
    file.close();
    return written == bytes.size();
}

/// 同一目录里每轮都用不同的临时文件（避免残留状态互相影响）。
QString freshFile(QTemporaryDir &dir, const QString &name)
{
    return dir.filePath(name);
}

/// 注入给 `Watcher` 的"算指纹"替身：进工作线程后先报到，再等测试放行。
///
/// 它不改变判定口径（放行后仍调 `stampOf`），只是把"读 + 哈希"这一段钉在测试手里：
/// 测试可以在它阻塞时断言 GUI 线程还活着、没有第二次派活。
struct BlockingStamp
{
    QMutex mutex;
    QWaitCondition gate;
    QThread *stampThread = nullptr;
    std::atomic<bool> entered{false};
    /// true = 先算再等（用来造一个"结果已经旧了"的场景）；false = 等完再算。
    bool computeBeforeWait = false;

    DataStamp operator()(const QString &path)
    {
        DataStamp computed;
        if (computeBeforeWait) {
            computed = stampOf(path);
        }
        {
            QMutexLocker<QMutex> locker(&mutex);
            stampThread = QThread::currentThread();
            entered.store(true);
            gate.wait(&mutex, 5000); // 测试失败时也别永久占住线程池
        }
        return computeBeforeWait ? computed : stampOf(path);
    }

    void release()
    {
        QMutexLocker<QMutex> locker(&mutex);
        gate.wakeAll();
    }
};
} // namespace

class DataChangeTest : public QObject
{
    Q_OBJECT

private slots:
    // ---- 纯函数：单文件指纹 ----

    void stamp_missingFileIsSentinel()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const DataStamp stamp = stampOf(dir.filePath(QStringLiteral("nope.json")));
        QCOMPARE(stamp.exists, false);
        QCOMPARE(stamp.size, qint64(0));
        QVERIFY(stamp.hash.isEmpty());
    }

    void stamp_emptyPathIsSentinel()
    {
        const DataStamp stamp = stampOf(QString());
        QCOMPARE(stamp.exists, false);
    }

    void stamp_ofSameContentIsEqual()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("a.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("{\"a\":1}")));
        const DataStamp first = stampOf(path);
        const DataStamp second = stampOf(path);
        QVERIFY(first.exists);
        QVERIFY(first == second);
        QCOMPARE(first.size, QByteArrayLiteral("{\"a\":1}").size());
        QVERIFY(!first.hash.isEmpty());
    }

    void stamp_ofDifferentContentOfSameSizeDiffers()
    {
        // 关键性质：大小相同、时间戳可能相同（同一刻度内连写），只有哈希能区分。
        // 这里不看时间戳，直接钉「同尺寸不同内容 → 指纹不等」。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("b.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("{\"a\":1}")));
        const DataStamp first = stampOf(path);
        QVERIFY(writeFile(path, QByteArrayLiteral("{\"a\":2}")));
        const DataStamp second = stampOf(path);
        QCOMPARE(second.size, first.size);
        QVERIFY(second != first);
        QVERIFY(second.hash != first.hash);
    }

    /// `contentStamp()` 只回答「监视器最近一次看到的**内容哈希**」，不读盘、不推进基线。
    /// 它是 Rust 读快照的指纹来源（ADR-0151）：必须与 `stampOf().hash` 逐字一致，
    /// 否则写后发布的条目永远命中不了。
    void contentStamp_mirrorsTheLastComputedHash()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        QVERIFY(writeFile(goals, QByteArrayLiteral("{\"a\":1}")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, QString(), QString()});
        QCOMPARE(watcher.contentStamp(goals), stampOf(goals).hash);

        // 变了之后要等一次判据（`changed()`）才更新；`contentStamp()` 本身不读盘。
        const QByteArray before = watcher.contentStamp(goals);
        QVERIFY(writeFile(goals, QByteArrayLiteral("{\"a\":2}")));
        QCOMPARE(watcher.contentStamp(goals), before);
        QVERIFY(watcher.changed());
        QCOMPARE(watcher.contentStamp(goals), stampOf(goals).hash);
        QVERIFY(watcher.contentStamp(goals) != before);

        // 不在监视清单里的路径 / 空路径 → 空指纹（带指纹的读会退回「总是解析」）。
        QVERIFY(watcher.contentStamp(freshFile(dir, QStringLiteral("other.json"))).isEmpty());
        QVERIFY(watcher.contentStamp(QString()).isEmpty());
    }

    // ---- 纯函数：多文件比对 ----

    void changedPaths_firstSightIsNotAChange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("c.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("x")));

        QHash<QString, DataStamp> seen;
        QVERIFY(changedPaths({path}, seen).isEmpty()); // 第一次见只记基线
        QVERIFY(changedPaths({path}, seen).isEmpty()); // 没动过
        QVERIFY(writeFile(path, QByteArrayLiteral("y")));
        QCOMPARE(changedPaths({path}, seen), QVector<QString>{path}); // 变了，报一次
        QVERIFY(changedPaths({path}, seen).isEmpty());                // 同一次变化不重复报
    }

    void changedPaths_appearingFileCountsAsChange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("new.json"));

        QHash<QString, DataStamp> seen;
        QVERIFY(changedPaths({path}, seen).isEmpty()); // 不存在 → 记哨兵
        QVERIFY(writeFile(path, QByteArrayLiteral("{}")));
        QCOMPARE(changedPaths({path}, seen), QVector<QString>{path}); // 首次出现算变化
    }

    void changedPaths_deletedFileCountsAsChange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("gone.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("{}")));

        QHash<QString, DataStamp> seen;
        QVERIFY(changedPaths({path}, seen).isEmpty());
        QVERIFY(QFile::remove(path));
        QCOMPARE(changedPaths({path}, seen), QVector<QString>{path});
        QVERIFY(changedPaths({path}, seen).isEmpty());
    }

    void changedPaths_reportsEveryChangedFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString one = freshFile(dir, QStringLiteral("one.json"));
        const QString two = freshFile(dir, QStringLiteral("two.json"));
        const QString three = freshFile(dir, QStringLiteral("three.json"));
        QVERIFY(writeFile(one, QByteArrayLiteral("1")));
        QVERIFY(writeFile(two, QByteArrayLiteral("2")));
        QVERIFY(writeFile(three, QByteArrayLiteral("3")));

        QHash<QString, DataStamp> seen;
        changedPaths({one, two, three}, seen); // 建基线
        QVERIFY(writeFile(one, QByteArrayLiteral("1b")));
        QVERIFY(writeFile(three, QByteArrayLiteral("3b")));
        // 顺序按输入清单，不受写入顺序影响；没动的 two 不出现。
        QCOMPARE(changedPaths({one, two, three}, seen), (QVector<QString>{one, three}));
    }

    void changedPaths_ignoresEmptyPaths()
    {
        QHash<QString, DataStamp> seen;
        QVERIFY(changedPaths({QString(), QString()}, seen).isEmpty());
        QVERIFY(seen.isEmpty());
    }

    void anyPathChanged_matchesOnlyTheFilesTheReaderReads()
    {
        // 读者声明"我读哪几份"，Watcher 只给"这次哪几份变了"（ADR-0074）。
        const QString goals = QStringLiteral("/d/goals.json");
        const QString sessions = QStringLiteral("/d/sessions.json");
        const QString settings = QStringLiteral("/d/settings.json");

        QVERIFY(anyPathChanged({sessions}, {sessions, goals}));
        QVERIFY(anyPathChanged({goals}, {sessions, goals}));
        QVERIFY(!anyPathChanged({settings}, {sessions, goals}));

        QVERIFY(!anyPathChanged({}, {sessions, goals}));
        QVERIFY(!anyPathChanged({goals}, {}));
        QVERIFY(anyPathChanged({goals}, {QString(), goals})); // 空路径项忽略
    }

    // ---- Watcher：把「变了」变成一次通知 ----

    void watcher_notifiesOncePerChange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("w.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QCOMPARE(watcher.paths(), QStringList{path});

        QSignalSpy spy(&watcher, &Watcher::dataChanged);
        QVERIFY(!watcher.changed()); // 刚设好路径 → 基线就是当前状态
        QCOMPARE(spy.count(), 0);

        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        QVERIFY(watcher.changed());
        QCOMPARE(spy.count(), 1);
        QVERIFY(!watcher.changed()); // 同一次变化不重复发
        QCOMPARE(spy.count(), 1);
    }

    void watcher_reportsWhichFilesChanged()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString one = freshFile(dir, QStringLiteral("one.json"));
        const QString two = freshFile(dir, QStringLiteral("two.json"));
        QVERIFY(writeFile(one, QByteArrayLiteral("1")));
        QVERIFY(writeFile(two, QByteArrayLiteral("2")));

        Watcher watcher;
        watcher.setPaths(DataPaths{one, two, QString()});
        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);

        QVERIFY(writeFile(one, QByteArrayLiteral("1b")));
        QVERIFY(watcher.changed());
        QCOMPARE(spy.count(), 1);
        const QVector<QString> paths = qvariant_cast<QVector<QString>>(spy.at(0).at(0));
        QCOMPARE(paths, QVector<QString>{one}); // 没动的 two 不出现
    }

    void watcher_notifyStaleReportsEveryWatchedFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        const QString settings = freshFile(dir, QStringLiteral("settings.json"));
        QVERIFY(writeFile(goals, QByteArrayLiteral("g")));
        QVERIFY(writeFile(settings, QByteArrayLiteral("s")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, QString(), settings});
        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);
        watcher.notifyStale();
        QCOMPARE(spy.count(), 1);
        const QVector<QString> paths = qvariant_cast<QVector<QString>>(spy.at(0).at(0));
        QCOMPARE(paths, (QVector<QString>{goals, settings}));
    }

    void watcher_rebaseSilencesOwnWrite()
    {
        // 对应「本进程自己写完设置」：写完 rebase()，下一次 changed() 不该报成外部改动。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("own.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QSignalSpy spy(&watcher, &Watcher::dataChanged);

        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        watcher.rebase();
        QVERIFY(!watcher.changed());
        QCOMPARE(spy.count(), 0);

        // rebase 之后真正的外部改动仍然报得出来。
        QVERIFY(writeFile(path, QByteArrayLiteral("3")));
        QVERIFY(watcher.changed());
        QCOMPARE(spy.count(), 1);
    }

    /// 自写回声抑制只重算刚写的那一份（ADR-0085）：`Settings::onChanged` 传过来的是
    /// settings.json 的路径，watcher 不该为此把 goals.json / sessions.json 也重读重哈希。
    void watcher_rebasesOnlyTheFileThatWasJustWritten()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        const QString sessions = freshFile(dir, QStringLiteral("sessions.json"));
        const QString settings = freshFile(dir, QStringLiteral("settings.json"));
        // goals 故意做大一点：改前这一下会把它整份读进来做 FNV。
        QVERIFY(writeFile(goals, QByteArray(1024 * 1024, 'g')));
        QVERIFY(writeFile(sessions, QByteArrayLiteral("s")));
        QVERIFY(writeFile(settings, QByteArrayLiteral("{}")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, sessions, settings});
        QCOMPARE(watcher.lastRebaseStamps(), 3); // setPaths 仍是「全部对齐」

        // 两个文件都变了；只对齐 settings.json → goals.json 的变化必须仍被报出来。
        // 若 `rebase(settings)` 偷偷把三份都重算一遍，下面这条会变 false（改动被吞掉）。
        QVERIFY(writeFile(goals, QByteArray(1024 * 1024, 'h')));
        QVERIFY(writeFile(settings, QByteArrayLiteral("{\"v\":1}")));
        watcher.rebase(settings);
        QCOMPARE(watcher.lastRebaseStamps(), 1);
        QVERIFY(watcher.changed()); // goals.json 的变化还在（没有被无关文件的对齐吞掉）

        // settings.json 自己写的那一次不再报；紧接着的检查是干净的。
        QVERIFY(writeFile(settings, QByteArrayLiteral("{\"v\":2}")));
        watcher.rebase(settings);
        QVERIFY(!watcher.changed());

        // 路径不在监视清单里 → 什么都不做（基线不推进）
        QVERIFY(writeFile(settings, QByteArrayLiteral("{\"v\":3}")));
        watcher.rebase(QStringLiteral("/not/watched.json"));
        QVERIFY(watcher.changed()); // 没被误当成"刚写过"
    }

    /// 已知指纹那条旁路（架构审查候选 10）：写会话已经对写出的字节算过 FNV，rebase 只补
    /// 一次 `QFileInfo`，不再 `readAll` + 哈希；对齐之后自己写的那一次仍不报。
    void watcher_rebaseWithKnownStampSkipsTheContentRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        QVERIFY(writeFile(goals, QByteArray(1024 * 1024, 'a')));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, QString(), QString()});
        QCOMPARE(watcher.lastRebaseStamps(), 1);
        QCOMPARE(watcher.lastRebaseReads(), 1); // setPaths 的整份对齐仍走 stampOf

        // 本进程刚写完：写出字节的指纹由调用点给（这里用 stampOf 模拟写会话那一份）。
        const QByteArray written(2 * 1024 * 1024, 'b');
        QVERIFY(writeFile(goals, written));
        const QByteArray known = stampOf(goals).hash;
        watcher.rebase(goals, known);
        QCOMPARE(watcher.lastRebaseStamps(), 1);
        QCOMPARE(watcher.lastRebaseReads(), 0); // 一次内容读取都没有
        QVERIFY(!watcher.changed());            // 自己写的那一次不报
        QCOMPARE(watcher.contentStamp(goals), known);

        // 旁路没有把基线弄钝：真正的外部改动仍然报得出来。
        QVERIFY(writeFile(goals, QByteArrayLiteral("external")));
        QVERIFY(watcher.changed());
    }

    /// 指纹为空 / 不是 FNV 的小写十六进制 → 回落旧路（读回来重算），不按猜的值记基线。
    void watcher_rebaseWithAnUnusableStampFallsBackToReadingTheFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        QVERIFY(writeFile(goals, QByteArrayLiteral("{}")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, QString(), QString()});

        QVERIFY(writeFile(goals, QByteArrayLiteral("{\"a\":1}")));
        watcher.rebase(goals, QByteArrayLiteral("DEADBEEF")); // 大写：格式不一致
        QCOMPARE(watcher.lastRebaseReads(), 1);
        QVERIFY(!watcher.changed());
        QCOMPARE(watcher.contentStamp(goals), stampOf(goals).hash);

        QVERIFY(writeFile(goals, QByteArrayLiteral("{\"a\":2}")));
        watcher.rebase(goals, QByteArray()); // 空：写失败/没拿到指纹
        QCOMPARE(watcher.lastRebaseReads(), 1);
        QVERIFY(!watcher.changed());
    }

    /// 即使调用点给了一个"形状合法但不对"的指纹，也不能把下一次真实变化吞掉：
    /// 基线里的哈希对不上磁盘，下一拍必须报出来（最多多报一次，绝不能漏报）。
    void watcher_rebaseWithAWrongButWellFormedStampStillReportsTheNextChange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        QVERIFY(writeFile(goals, QByteArrayLiteral("{}")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, QString(), QString()});
        QVERIFY(writeFile(goals, QByteArrayLiteral("{\"a\":1}")));
        watcher.rebase(goals, QByteArrayLiteral("deadbeef"));
        QCOMPARE(watcher.lastRebaseReads(), 0); // 确实走了旁路
        QVERIFY(watcher.changed());             // 但哈希不对 → 报出来，不安静吞掉
    }

    void watcher_setPathsRebaselines()
    {
        // 切换数据目录（设置页改存储路径）后，新目录里已有的文件不该被当成「刚变过」。
        QTemporaryDir first;
        QTemporaryDir second;
        QVERIFY(first.isValid() && second.isValid());
        const QString oldPath = freshFile(first, QStringLiteral("d.json"));
        const QString newPath = freshFile(second, QStringLiteral("d.json"));
        QVERIFY(writeFile(oldPath, QByteArrayLiteral("old")));
        QVERIFY(writeFile(newPath, QByteArrayLiteral("new")));

        Watcher watcher;
        watcher.setPaths(DataPaths{oldPath, QString(), QString()});
        QSignalSpy spy(&watcher, &Watcher::dataChanged);
        watcher.setPaths(DataPaths{newPath, QString(), QString()});
        QVERIFY(!watcher.changed()); // 换目录 = 重建基线
        QCOMPARE(spy.count(), 0);
    }

    void watcher_emptyPathsNeverReport()
    {
        Watcher watcher;
        watcher.setPaths(DataPaths{});
        QSignalSpy spy(&watcher, &Watcher::dataChanged);
        QVERIFY(!watcher.changed());
        QCOMPARE(spy.count(), 0);
    }

    void watcher_timerPollsAndNotifies()
    {
        // 自动轮询这条路径（各窗口在生产里走的就是它）：定时器真的在跑、间隔设得上、
        // 变了会发一次通知。ADR-0071 起定时器走 `pollAsync()`，所以这一条同时是异步路径的
        // 端到端：起跳 → 工作线程算指纹 → 回 GUI 线程发信号。用 50ms 间隔把等待压到 2s 内。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("tick.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        Watcher watcher;
        watcher.setInterval(50);
        QCOMPARE(watcher.interval(), 50);
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QVERIFY(!watcher.isRunning());

        QSignalSpy spy(&watcher, &Watcher::dataChanged);
        watcher.start();
        QVERIFY(watcher.isRunning());
        // 起跳后即使没变也不该误报：跑过两个间隔再确认计数仍是 0。
        QTest::qWait(150);
        QCOMPARE(spy.count(), 0);

        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        watcher.stop();
        QVERIFY(!watcher.isRunning());
    }

    // ---- Watcher：事件闸门（ADR-0076）----
    //
    // 这一组走**生产路径**：事件源（QFileSystemWatcher）标脏 → 100ms 去抖 → `pollAsync()`
    // 在工作线程算指纹 → 回 GUI 线程比对。判据仍是 mtime + size + 内容哈希，事件只决定
    // "什么时候算"。

    void watcher_eventGateStaysIdleWithoutEvents()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("idle.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QVERIFY2(watcher.eventGateActive(), "临时目录上事件源不可用：本机/该盘不支持通知");
        watcher.setInterval(20); // 回落轮询会很快，闸门健康时这一拍不该读
        watcher.start();

        const quint64 baseline = watcher.stampCount();
        QTest::qWait(400); // 20 个 tick
        QCOMPARE(watcher.stampCount(), baseline); // 空闲：一次 `stampOf` 都不该跑

        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);
        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        QVERIFY(watcher.stampCount() > baseline); // 事件真的换来了"读 + 哈希"
        watcher.stop();
    }

    void watcher_eventGateReportsOnlyTheWrittenFileOnce()
    {
        // 外部依次写 goals / sessions / settings，各一次：清单只出现那一个文件，
        // 且同一变化不会因为文件事件 + 目录事件各来一次而报两遍。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        const QString sessions = freshFile(dir, QStringLiteral("sessions.json"));
        const QString settings = freshFile(dir, QStringLiteral("settings.json"));
        QVERIFY(writeFile(goals, QByteArrayLiteral("g1")));
        QVERIFY(writeFile(sessions, QByteArrayLiteral("s1")));
        QVERIFY(writeFile(settings, QByteArrayLiteral("x1")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, sessions, settings});
        QVERIFY(watcher.eventGateActive());
        watcher.start();
        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);

        const auto writeAndExpectOnly = [&](const QString &path, const QByteArray &bytes) {
            const int before = spy.count();
            QVERIFY(writeFile(path, bytes));
            QTRY_COMPARE_WITH_TIMEOUT(spy.count(), before + 1, 2000);
            const QVector<QString> paths =
                qvariant_cast<QVector<QString>>(spy.at(before).at(0));
            QCOMPARE(paths, QVector<QString>{path});
            QTest::qWait(250); // 同一次变化不再报第二遍
            QCOMPARE(spy.count(), before + 1);
        };

        writeAndExpectOnly(goals, QByteArrayLiteral("g2"));
        writeAndExpectOnly(sessions, QByteArrayLiteral("s2"));
        writeAndExpectOnly(settings, QByteArrayLiteral("x2"));
        watcher.stop();
    }

    /// 候选 12：一次 settings 写只重读 settings.json；没报事件的 goals.json / sessions.json
    /// 走 mtime + size 复用旧哈希（`readCount` 不涨）。随后外部改 goals 仍必须被读到。
    void watcher_eventGateReadsOnlyTheFileThatChanged()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        const QString sessions = freshFile(dir, QStringLiteral("sessions.json"));
        const QString settings = freshFile(dir, QStringLiteral("settings.json"));
        // goals 故意做大：改前这一拍会把它整份 readAll + FNV。
        QVERIFY(writeFile(goals, QByteArray(2 * 1024 * 1024, 'g')));
        QVERIFY(writeFile(sessions, QByteArrayLiteral("[]")));
        QVERIFY(writeFile(settings, QByteArrayLiteral("{\"v\":0}")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, sessions, settings});
        QVERIFY2(watcher.eventGateActive(), "临时目录上事件源不可用：本机/该盘不支持通知");
        watcher.start();
        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);

        const quint64 goalsReads = watcher.readCount(goals);
        const quint64 sessionsReads = watcher.readCount(sessions);
        // 写一次 settings.json（与设置页保存同一个外部写入形状）。
        QVERIFY(writeFile(settings, QByteArrayLiteral("{\"v\":1}")));
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
        QCOMPARE(qvariant_cast<QVector<QString>>(spy.at(0).at(0)),
                 QVector<QString>{settings});
        // 判据：没有事件的 goals / sessions 一次内容读取都没有，且它们被 stat 复用。
        QCOMPARE(watcher.readCount(goals), goalsReads);
        QCOMPARE(watcher.readCount(sessions), sessionsReads);
        QCOMPARE(watcher.lastPollStamps(), 1);
        QCOMPARE(watcher.lastPollReuses(), 2);

        // 外部改 goals：事件路径就是 goals，仍要全文读并报出来。
        const quint64 goalsReadsBeforeExternal = watcher.readCount(goals);
        {
            QFile file(goals);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Append));
            QCOMPARE(file.write("x", 1), qint64(1));
        }
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 2000);
        QCOMPARE(qvariant_cast<QVector<QString>>(spy.at(1).at(0)),
                 QVector<QString>{goals});
        QCOMPARE(watcher.readCount(goals), goalsReadsBeforeExternal + 1);
        QCOMPARE(watcher.lastPollStamps(), 1);
        watcher.stop();
    }

    /// 公开的 `pollAsync()`（测试 / 探针 / 闸门回落的第一拍）仍是**整份清单**都算：
    /// 候选 12 的 stat 复用只在"生产事件路径明确报了某几份文件"时生效。
    void watcher_publicPollAsyncStillReadsEveryFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = freshFile(dir, QStringLiteral("goals.json"));
        const QString sessions = freshFile(dir, QStringLiteral("sessions.json"));
        const QString settings = freshFile(dir, QStringLiteral("settings.json"));
        QVERIFY(writeFile(goals, QByteArray(1024 * 1024, 'g')));
        QVERIFY(writeFile(sessions, QByteArrayLiteral("[]")));
        QVERIFY(writeFile(settings, QByteArrayLiteral("{}")));

        Watcher watcher;
        watcher.setPaths(DataPaths{goals, sessions, settings});
        const quint64 goalsReads = watcher.readCount(goals);

        QVERIFY(watcher.pollAsync());
        QTRY_VERIFY_WITH_TIMEOUT(!watcher.isPolling(), 2000);
        QCOMPARE(watcher.readCount(goals), goalsReads + 1);
        QCOMPARE(watcher.lastPollStamps(), 3);
        QCOMPARE(watcher.lastPollReuses(), 0);
    }

    void watcher_eventGateStillCatchesSameSizeRewrite()
    {
        // 事件闸门不能把 ADR-0008 的核心保证弄丢：mtime 与 size 都可能不变，
        // 只有内容哈希能兜住同一刻度内的连写。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("rewrite.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("aa")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QVERIFY(watcher.eventGateActive());
        watcher.start();
        QSignalSpy spy(&watcher, &Watcher::dataChanged);
        QSignalSpy pathSpy(&watcher, &Watcher::dataChangedPaths);

        QVERIFY(writeFile(path, QByteArrayLiteral("bb"))); // 同尺寸、可能同一刻度
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
        QCOMPARE(qvariant_cast<QVector<QString>>(pathSpy.at(0).at(0)),
                 QVector<QString>{path});
        watcher.stop();
    }

    void watcher_eventGateHandlesDeleteAndRecreate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("phoenix.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QVERIFY(watcher.eventGateActive());
        watcher.start();
        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);

        QVERIFY(QFile::remove(path)); // 删除也算一次变化
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
        QCOMPARE(qvariant_cast<QVector<QString>>(spy.at(0).at(0)), QVector<QString>{path});

        QVERIFY(writeFile(path, QByteArrayLiteral("2"))); // 重建也算
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 2000);
        QCOMPARE(qvariant_cast<QVector<QString>>(spy.at(1).at(0)), QVector<QString>{path});
        QVERIFY(watcher.eventGateActive()); // 目录订阅还在：没有因为文件没了就整层回落
        watcher.stop();
    }

    void watcher_eventGateRebaseSilencesOwnWrite()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("own.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QVERIFY(watcher.eventGateActive());
        watcher.start();
        QSignalSpy spy(&watcher, &Watcher::dataChanged);

        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        watcher.rebase(); // 本进程自己写完：基线推进到 "2"
        QTest::qWait(300); // 文件事件在这之后到达，也不该报
        QCOMPARE(spy.count(), 0);

        QVERIFY(writeFile(path, QByteArrayLiteral("3"))); // 外部改动仍报
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
        watcher.stop();
    }

    void watcher_eventGateSetPathsRebuildsWatches()
    {
        QTemporaryDir first;
        QTemporaryDir second;
        QVERIFY(first.isValid() && second.isValid());
        const QString oldPath = freshFile(first, QStringLiteral("d.json"));
        const QString newPath = freshFile(second, QStringLiteral("d.json"));
        QVERIFY(writeFile(oldPath, QByteArrayLiteral("old")));
        QVERIFY(writeFile(newPath, QByteArrayLiteral("new")));

        Watcher watcher;
        watcher.setPaths(DataPaths{oldPath, QString(), QString()});
        QVERIFY(watcher.eventGateActive());
        watcher.start();
        QSignalSpy spy(&watcher, &Watcher::dataChanged);

        watcher.setPaths(DataPaths{newPath, QString(), QString()}); // 换数据目录
        QVERIFY(watcher.eventGateActive());
        QVERIFY(writeFile(oldPath, QByteArrayLiteral("old-2"))); // 旧目录不再属于我
        QTest::qWait(300);
        QCOMPARE(spy.count(), 0);

        QVERIFY(writeFile(newPath, QByteArrayLiteral("new-2"))); // 新目录仍然盯着
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
        watcher.stop();
    }

    void watcher_eventGateFallsBackWhenTheDirectoryIsMissing()
    {
        // 事件源建不起来（目录还不存在）→ 闸门关闭，但 1s 轮询必须照旧抓到
        // "文件首次出现"。这是 fail-open：宁可多读，不能漏变更。
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString dataDir = root.filePath(QStringLiteral("later"));
        const QString path = dataDir + QStringLiteral("/goals.json");

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QVERIFY(!watcher.eventGateActive());
        watcher.setInterval(20);
        watcher.start();
        QSignalSpy spy(&watcher, &Watcher::dataChangedPaths);

        QVERIFY(QDir().mkpath(dataDir));
        QVERIFY(writeFile(path, QByteArrayLiteral("{}")));
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
        QCOMPARE(qvariant_cast<QVector<QString>>(spy.at(0).at(0)), QVector<QString>{path});
        watcher.stop();
    }

    // ---- Watcher：异步指纹（ADR-0071）----

    void watcher_asyncPollRunsTheStampOffTheGuiThread()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("async.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        auto gate = std::make_shared<BlockingStamp>();
        Watcher watcher([gate](const QString &p) { return (*gate)(p); });
        watcher.setPaths(DataPaths{path, QString(), QString()});

        QThread *signalThread = nullptr;
        connect(&watcher, &Watcher::dataChanged, &watcher,
                [&signalThread]() { signalThread = QThread::currentThread(); });
        QSignalSpy spy(&watcher, &Watcher::dataChanged);

        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        QVERIFY(watcher.pollAsync());
        QVERIFY(watcher.isPolling());
        QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(), 2000);

        QThread *stampThread = nullptr;
        {
            QMutexLocker<QMutex> locker(&gate->mutex);
            stampThread = gate->stampThread;
        }
        QVERIFY(stampThread != nullptr);
        QVERIFY2(stampThread != QThread::currentThread(),
                 "内容读取 + 哈希必须跑在工作线程，不能在 GUI 线程");
        QCOMPARE(spy.count(), 0);      // 工作线程还卡着：GUI 线程没被它挡住
        QVERIFY(!watcher.pollAsync()); // 在飞时不叠第二份，这一拍直接跳过

        gate->release();
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(signalThread, QThread::currentThread()); // 信号仍回到 GUI 线程发
        QVERIFY(!watcher.isPolling());
        QVERIFY(watcher.lastHashMicros() > 0); // 工作线程真的读了文件（不是空跑）
    }

    void watcher_asyncPollStillCatchesSameSizeRewrite()
    {
        // 异步化不能把这条保证弄丢：mtime 与 size 都可能不变，只有内容哈希能兜住。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("rewrite.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("aa")));

        Watcher watcher;
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QSignalSpy spy(&watcher, &Watcher::dataChanged);

        QVERIFY(writeFile(path, QByteArrayLiteral("bb"))); // 同尺寸、可能同一刻度
        QVERIFY(watcher.pollAsync());
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
        if (watcher.pollAsync()) {
            QTest::qWait(100); // 同一内容：再走一轮也不该报第二次
        }
        QCOMPARE(spy.count(), 1);
    }

    void watcher_asyncResultIsDroppedWhenTheBaselineMoves()
    {
        // 派活之后、结果回来之前，本进程自己写了文件并 `rebase()`：那一份按旧基线算出的
        // 结果必须丢弃，否则会把自己写的那次报成外部改动。
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = freshFile(dir, QStringLiteral("stale.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral("1")));

        auto gate = std::make_shared<BlockingStamp>();
        gate->computeBeforeWait = true;
        Watcher watcher([gate](const QString &p) { return (*gate)(p); });
        watcher.setPaths(DataPaths{path, QString(), QString()});
        QSignalSpy spy(&watcher, &Watcher::dataChanged);

        QVERIFY(writeFile(path, QByteArrayLiteral("2")));
        QVERIFY(watcher.pollAsync());
        QTRY_VERIFY_WITH_TIMEOUT(gate->entered.load(), 2000);

        // 结果里是 "2"，但基线现在推进到 "3"。
        QVERIFY(writeFile(path, QByteArrayLiteral("3")));
        watcher.rebase();
        gate->release();

        QTRY_VERIFY_WITH_TIMEOUT(!watcher.isPolling(), 2000);
        QTest::qWait(50);
        QCOMPARE(spy.count(), 0);
    }

    void watcher_asyncPollWithoutPathsDoesNothing()
    {
        Watcher watcher;
        watcher.setPaths(DataPaths{});
        QVERIFY(!watcher.pollAsync());
        QVERIFY(!watcher.isPolling());
    }
};

QTEST_MAIN(DataChangeTest)
#include "DataChangeTest.moc"
