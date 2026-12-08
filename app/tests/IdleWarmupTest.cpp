// 启动预热队列（`controls/IdleWarmup`，ADR-0072）的单测。
//
// 这一层只有一条规则，但它是"预热不挡用户"的唯一判据：**一步一拍**——`start()` 不同步
// 跑任何 step，每个 step 之间回到事件循环；`false` 停整条队列，`cancel()` 停掉余下。
// 页面侧只剩"这一步要不要做"的判据（页面是否已可见），排队与让出都在这里。
//
// "回到事件循环"用**投递事件**来钉，不用墙钟：第一步投一个 queued call，第二步检查它
// 有没有被派发过。两步若在同一个调用栈里连跑，第二步看到的一定还是 false。
// （`SearchDebounceTest` 那种 qWait 断言会随机器负载抖动，这里刻意不用。）
#include <QMetaObject>
#include <QtTest>

#include "controls/IdleWarmup.h"

using namespace jiwei;

class IdleWarmupTest : public QObject
{
    Q_OBJECT

private slots:
    void startDoesNotRunStepsSynchronously()
    {
        QVector<int> ran;
        IdleWarmup warmup(10);
        for (int i = 0; i < 3; ++i) {
            warmup.enqueue([&ran, i]() {
                ran.append(i);
                return true;
            });
        }
        warmup.start();
        QVERIFY(warmup.isRunning());
        QCOMPARE(ran.size(), 0); // 调用 start() 的栈上没有 step
        QTRY_COMPARE_WITH_TIMEOUT(ran.size(), 3, 2000);
        QCOMPARE(ran, (QVector<int>{0, 1, 2}));
        QVERIFY(!warmup.isRunning());
        QCOMPARE(warmup.stepsRun(), 3);
    }

    void stepsSeeTheEventLoopBetweenThem()
    {
        bool turned = false;
        bool turnedBeforeSecondStep = false;
        QObject context; // queued call 的落点（只需要活到测试结束）
        QVector<int> ran;

        IdleWarmup warmup(1);
        warmup.enqueue([&]() {
            ran.append(0);
            // 投递一个"事件循环真的转了一拍"的标记：posted event 在下一拍开头派发。
            QMetaObject::invokeMethod(&context, [&turned]() { turned = true; },
                                      Qt::QueuedConnection);
            return true;
        });
        warmup.enqueue([&]() {
            ran.append(1);
            turnedBeforeSecondStep = turned;
            return true;
        });
        warmup.start();

        QTRY_COMPARE_WITH_TIMEOUT(ran.size(), 2, 2000);
        QVERIFY2(turnedBeforeSecondStep,
                 "第二步之前事件循环没有转：两步在同一个调用栈里连跑了");
        QVERIFY(turned);
    }

    void falseStopsTheWholeQueue()
    {
        QVector<int> ran;
        IdleWarmup warmup(10);
        warmup.enqueue([&ran]() {
            ran.append(0);
            return false; // 例如主窗已经隐藏
        });
        warmup.enqueue([&ran]() {
            ran.append(1);
            return true;
        });
        warmup.start();

        QTRY_VERIFY_WITH_TIMEOUT(!warmup.isRunning(), 2000);
        QCOMPARE(ran, (QVector<int>{0}));
        QTest::qWait(60);
        QCOMPARE(ran, (QVector<int>{0})); // 余下的不会再跑
        QCOMPARE(warmup.stepsRun(), 1);
    }

    void cancelFromInsideAStepStopsTheQueue()
    {
        QVector<int> ran;
        IdleWarmup warmup(10);
        warmup.enqueue([&]() {
            ran.append(0);
            warmup.cancel(); // 例如用户点了侧栏：余下的不用做了
            return true;
        });
        warmup.enqueue([&ran]() {
            ran.append(1);
            return true;
        });
        warmup.start();

        QTRY_VERIFY_WITH_TIMEOUT(!warmup.isRunning(), 2000);
        QTest::qWait(60);
        QCOMPARE(ran, (QVector<int>{0}));
    }

    void emptyQueueDoesNothing()
    {
        IdleWarmup warmup;
        warmup.start();
        QVERIFY(!warmup.isRunning());
        QCOMPARE(warmup.stepsRun(), 0);
    }

    void startingTwiceDoesNotRunStepsTwice()
    {
        QVector<int> ran;
        IdleWarmup warmup(10);
        warmup.enqueue([&ran]() {
            ran.append(0);
            return true;
        });
        warmup.enqueue([&ran]() {
            ran.append(1);
            return true;
        });
        warmup.start();
        warmup.start(); // 已经起跑：第二次是 no-op
        QTRY_COMPARE_WITH_TIMEOUT(ran.size(), 2, 2000);
        QCOMPARE(ran, (QVector<int>{0, 1}));
        QCOMPARE(warmup.stepsRun(), 2);
    }
};

QTEST_GUILESS_MAIN(IdleWarmupTest)
#include "IdleWarmupTest.moc"
