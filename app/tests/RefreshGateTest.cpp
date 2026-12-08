// 隐藏页刷新闸门（`controls/RefreshGate`）的单测。
//
// 这一层只有一条规则，但它是"隐藏页不做无用功"的唯一判据：数据变化时可见就刷、
// 不可见只记脏；`showEvent` 只看脏不脏。统计页 / 目标页都把 `isVisible()` 传进来，
// 因此这里把两条分支都钉住，页面里只剩一句 `if`（见 ADR-0065）。
//
// 限制：页面本身要完整 `AppContext` 与 FFI，才能构造出来；Qt 单测里没有现成的
// "隐藏页收信号"夹具，所以真正可观察的断言落在这个纯口径上。页面侧的接线是
// `RefreshGate::onDataChanged(isVisible())` 一行，没有第二套判断。
#include <QtTest>

#include "controls/RefreshGate.h"

using namespace jiwei;

class RefreshGateTest : public QObject
{
    Q_OBJECT

private slots:
    void firstShowRefreshesOnce()
    {
        RefreshGate gate;
        QVERIFY(gate.isDirty()); // 构造时没预载：首次显示必须取数
        QVERIFY(gate.shouldRefreshOnShow());
        QVERIFY(!gate.isDirty());
        QVERIFY(!gate.shouldRefreshOnShow()); // 再显示不重复刷
    }

    void visibleChangeRefreshesImmediatelyAndStaysClean()
    {
        RefreshGate gate;
        gate.markClean();
        QVERIFY(gate.onDataChanged(true)); // 可见：调用方立刻 loadData()/rebuildCards()
        QVERIFY(!gate.isDirty());
        QVERIFY(!gate.shouldRefreshOnShow()); // 已经刷过，show 不再补
    }

    void hiddenChangeOnlyMarksDirty()
    {
        RefreshGate gate;
        gate.markClean();
        QVERIFY(!gate.onDataChanged(false)); // 不可见：不返回"现在刷"
        QVERIFY(gate.isDirty());
        QVERIFY(gate.shouldRefreshOnShow()); // 下次显示补一次
        QVERIFY(!gate.isDirty());
    }

    void manyHiddenChangesCollapseIntoOneShowRefresh()
    {
        RefreshGate gate;
        gate.markClean();
        for (int i = 0; i < 5; ++i) {
            QVERIFY(!gate.onDataChanged(false));
        }
        QVERIFY(gate.isDirty());
        QVERIFY(gate.shouldRefreshOnShow()); // 多次变化只补一次
        QVERIFY(!gate.shouldRefreshOnShow());
    }

    void explicitRefreshClearsDirtySoShowDoesNotRepeat()
    {
        RefreshGate gate;
        gate.markClean();
        QVERIFY(!gate.onDataChanged(false));
        gate.markClean(); // 例如隐藏期间走了一次显式刷新
        QVERIFY(!gate.shouldRefreshOnShow());
    }

    void failedRefreshCanStayDirtyForNextShow()
    {
        RefreshGate gate;
        QVERIFY(gate.shouldRefreshOnShow());
        gate.markDirty(); // 取数失败（快照无效）：保留旧画面，下次显示再试
        QVERIFY(gate.isDirty());
        QVERIFY(gate.shouldRefreshOnShow());
    }

    void startsCleanOnlyWhenAsked()
    {
        RefreshGate gate(false);
        QVERIFY(!gate.isDirty());
        QVERIFY(!gate.shouldRefreshOnShow());
    }
};

QTEST_APPLESS_MAIN(RefreshGateTest)

#include "RefreshGateTest.moc"
