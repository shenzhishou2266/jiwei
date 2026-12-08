// 活实例表的单元测试（架构审查候选 6）。
//
// 这张表是**机制**（`windows/LiveInstances.h`），两个使用者（播放模型、录音会话）靠它做
// 应用级判定。机制本身的错误是静默的：
//
//   - 少注册一个实例 → "别处看不见它"（该停的没停、该灰的没灰）；
//   - 注销发生在成员拆完之后 → 遍历时碰到一个正在拆的自己；
//   - 两张表混成一张 → 录音会话被当成播放模型去问。
//
// 所以这里钉的是机制本身：按类型分表、注册顺序、`others` 的内容、`all` 的引用语义与
// `others` 的拷贝语义、以及"构造注册 / 析构注销"这条使用写法（两个真实使用者就是这么用的）
// 之后表里不留名字。真实使用者那一层的行为由 `VoicePlaybackTest` 的两条
// （`anotherLiveModelIsStoppedWhenThisOneStarts` / `destroyedModelsAreForgotten`）守着。
#include "windows/LiveInstances.h"

#include <QtTest>

#include <memory>

using namespace jiwei;

namespace
{
/// 扮演两个真实使用者的"活实例"：只借用机制，不带任何策略（策略在它们各自的文件里）。
struct Player
{
    Player() { live_instances::add(this); }
    ~Player() { live_instances::remove(this); }
};

struct Recorder
{
    Recorder() { live_instances::add(this); }
    ~Recorder() { live_instances::remove(this); }
};
} // namespace

class LiveInstancesTest : public QObject
{
    Q_OBJECT

private slots:
    /// 空的开始：两张表都从空起（测试进程里没有别的使用者——上面那两个 struct 是仅有的）。
    void tablesStartEmpty()
    {
        QVERIFY(live_instances::all<Player>().isEmpty());
        QVERIFY(live_instances::all<Recorder>().isEmpty());
    }

    /// 注册按注册顺序进表；出了作用域（析构第一步注销）就没了——"死了还留着"正是
    /// 两个使用者最怕的那件事（别处下一次遍历就会去碰它）。
    void addAndRemoveFollowRegistrationOrder()
    {
        Player a;
        Player b;
        QCOMPARE(live_instances::all<Player>().size(), 2);
        QCOMPARE(live_instances::all<Player>().at(0), &a);
        QCOMPARE(live_instances::all<Player>().at(1), &b);

        {
            Player c;
            QCOMPARE(live_instances::all<Player>().size(), 3);
        }
        // c 走了：表里不留名字（构造注册 / 析构注销这条写法逐条钉住）
        QCOMPARE(live_instances::all<Player>().size(), 2);
        QCOMPARE(live_instances::all<Player>().at(0), &a);
        QCOMPARE(live_instances::all<Player>().at(1), &b);
    }

    /// **按类型分表**：同一个进程里两种实例同时在世，互不可见——这是"一个类型一张表"的
    /// 全部意义（录音会话不该在播放模型的表里）。
    void tablesArePerType()
    {
        Player player;
        Recorder recorder;

        QCOMPARE(live_instances::all<Player>().size(), 1);
        QCOMPARE(live_instances::all<Player>().at(0), &player);
        QCOMPARE(live_instances::all<Recorder>().size(), 1);
        QCOMPARE(live_instances::all<Recorder>().at(0), &recorder);
    }

    /// `others(self)`：只差自己，顺序不变。
    void othersExcludesSelfOnly()
    {
        Player a;
        Player b;
        Player c;

        const QList<Player *> aroundB = live_instances::others(&b);
        QCOMPARE(aroundB.size(), 2);
        QCOMPARE(aroundB.at(0), &a);
        QCOMPARE(aroundB.at(1), &c);
        QVERIFY(!aroundB.contains(&b));
    }

    /// `all` 是**表本身**的引用（广播直接遍历它），`others` 是**拷贝**：拿到它之后再往表里
    /// 加人，手上那份不受影响——调用方的遍历不依赖"遍历期间表不动"这条隐性约定。
    void allIsTheTableAndOthersIsACopy()
    {
        Player a;
        Player b;

        const QList<Player *> snapshot = live_instances::others(&a);
        QCOMPARE(snapshot.size(), 1);

        Player c; // 表变了
        QCOMPARE(live_instances::all<Player>().size(), 3);
        QCOMPARE(snapshot.size(), 1); // 手上那份不动
        QCOMPARE(snapshot.at(0), &b);
    }

    /// 析构即注销（两个真实使用者的写法）：`reset()` 之后别处再也看不到它。
    void destroyedInstancesLeaveTheTable()
    {
        auto player = std::make_unique<Player>();
        Player *raw = player.get();
        Player watcher; // 从别处看：它在表里

        QVERIFY(live_instances::others(&watcher).contains(raw));

        player.reset();
        QVERIFY(!live_instances::others(&watcher).contains(raw));
        // 现在表里只剩 watcher 自己：`others` 是空（"只剩自己"那一档）
        QVERIFY(live_instances::others(&watcher).isEmpty());
        QCOMPARE(live_instances::all<Player>().size(), 1);
    }
};

QTEST_MAIN(LiveInstancesTest)
#include "LiveInstancesTest.moc"
