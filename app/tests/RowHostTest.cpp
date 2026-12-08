// 行池（`controls/RowHost`，ADR-0073 收窄后的接口）的单元测试。
//
// 它只服务时间线（外加目标页用的两个静态滚动 helper），所以测试只钉住真正在用的契约：
//   - 同键复用同一个控件；`beginRound` 清取用账，`hideUnclaimed` 只隐藏不销毁；
//   - `retireNow` 摘账并把旧行 hide → 脱离父级 → `deleteLater`（不闪顶层小窗）；
//   - `clear` 退役整池；空主键不进池；
//   - 挂载顺序由调用方负责：`claim()` 不挂载，重新挂载前必须先摘掉布局项（ADR-0013）；
//   - 滚动 helper 找得到外层 `QScrollArea`。
//
// **不再测** `reconcile` / `Options` / 自动补挂 / 滚动恢复：那半接口没有生产调用方，
// 已按删除测试删掉（见 ADR-0073）。
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QtTest>

#include "controls/RowHost.h"

using namespace jiwei;

namespace
{
/// 一个最小列表：layout + target，外面套一个滚动区（滚动 helper 那一项要它）。
struct Fixture
{
    QWidget page;
    QScrollArea area;
    QWidget target;
    QVBoxLayout layout;

    Fixture()
    {
        auto *pageLayout = new QVBoxLayout(&page);
        pageLayout->setContentsMargins(0, 0, 0, 0);
        area.setWidgetResizable(true);
        target.setMinimumHeight(600); // 撑出滚动范围
        layout.setContentsMargins(0, 0, 0, 0);
        target.setLayout(&layout);
        area.setWidget(&target);
        pageLayout->addWidget(&area);
        page.resize(200, 120);
        page.show();
        QTest::qWait(20);
    }
};

/// 建一个带文本的标签行（充当"卡片"）。
QLabel *makeRow(const QString &text)
{
    return new QLabel(text);
}

/// 布局里按顺序的标签文本（跳过 stretch 之类非控件项）。
QStringList rowTexts(const QVBoxLayout &layout)
{
    QStringList texts;
    for (int i = 0; i < layout.count(); ++i) {
        if (QLabel *label = qobject_cast<QLabel *>(layout.itemAt(i)->widget())) {
            texts << label->text();
        }
    }
    return texts;
}
} // namespace

class RowHostTest : public QObject
{
    Q_OBJECT

private slots:
    void claimReusesTheSameWidgetForTheSameKey()
    {
        Fixture fx;
        RowHost host(&fx.layout);
        int creates = 0;

        host.beginRound();
        QWidget *first = host.claim(QStringLiteral("a"), [&]() {
            ++creates;
            return static_cast<QWidget *>(makeRow(QStringLiteral("a")));
        });
        QWidget *again = host.claim(QStringLiteral("a"), [&]() {
            ++creates;
            return static_cast<QWidget *>(makeRow(QStringLiteral("again")));
        });

        QCOMPARE(first, again); // 同键 → 同一控件，不重建
        QCOMPARE(creates, 1);
        QCOMPARE(host.pooledCount(), 1);
        QCOMPARE(host.pooledKeys(), QStringList{QStringLiteral("a")});
    }

    void beginRoundAndHideUnclaimedDriveVisibility()
    {
        Fixture fx;
        RowHost host(&fx.layout);
        int creates = 0;

        // 复刻时间线一轮：开一轮 → 逐行 claim（并挂上、显示）→ 收可见性
        const auto showOnly = [&](const QStringList &keys) {
            host.beginRound();
            for (const QString &key : keys) {
                QLabel *row = static_cast<QLabel *>(host.claim(key, [&]() {
                    ++creates;
                    return makeRow(key);
                }));
                fx.layout.addWidget(row);
                row->show();
            }
            host.hideUnclaimed();
        };

        showOnly({QStringLiteral("a"), QStringLiteral("b")});
        QCOMPARE(creates, 2);
        auto *a = static_cast<QLabel *>(host.pooledRow(QStringLiteral("a")));
        auto *b = static_cast<QLabel *>(host.pooledRow(QStringLiteral("b")));
        QVERIFY(a != nullptr && b != nullptr);
        QVERIFY2(!a->isHidden() && !b->isHidden(), "第一轮两行都该显示");

        // 只留 b：a 必须被隐藏（且不销毁）——"筛选"这件事的全部意义就在这一步
        showOnly({QStringLiteral("b")});
        QCOMPARE(creates, 2); // 复用，没有重建
        QVERIFY2(a->isHidden(), "这一轮没取用的行必须被隐藏，否则筛选等于没生效");
        QVERIFY2(!b->isHidden(), "这一轮取用的行必须可见");

        // 再切回来还是同一个控件（复用 + 可见性对称）
        showOnly({QStringLiteral("a")});
        QCOMPARE(creates, 2);
        QVERIFY2(!a->isHidden(), "切回来的行必须重新可见");
        QVERIFY2(b->isHidden(), "切走的那一行必须被隐藏");
    }

    void retireNowRemovesTheRowFromThePoolAndDefersDestruction()
    {
        // "这一行没法就地更新"时用它换掉旧行：池里的账必须摘干净，否则下一次 claim()
        // 还会把旧控件交回来（幽灵行）；退役顺序是 hide → 脱离父级 → deleteLater。
        Fixture fx;
        RowHost host(&fx.layout);
        QPointer<QLabel> oldRow;

        host.beginRound();
        QLabel *row = static_cast<QLabel *>(host.claim(QStringLiteral("k"), [&]() {
            oldRow = makeRow(QStringLiteral("v1"));
            return oldRow.data();
        }));
        fx.layout.addWidget(row);
        row->show();
        QTest::qWait(20);

        host.retireNow(row);
        QVERIFY(host.pooledRow(QStringLiteral("k")) == nullptr);
        QCOMPARE(host.pooledCount(), 0);
        QVERIFY(!oldRow.isNull());        // deleteLater：还没真的销毁
        QVERIFY(oldRow->isHidden());      // 但当场就不显示了
        QVERIFY(oldRow->parent() == nullptr); // 已脱离父级（不会变成顶层小窗）
        QTest::qWait(20);
        QVERIFY(oldRow.isNull());

        host.beginRound();
        QLabel *replacement =
            static_cast<QLabel *>(host.claim(QStringLiteral("k"), []() { return makeRow(QStringLiteral("v2")); }));
        QVERIFY(replacement != nullptr);
        QCOMPARE(replacement->text(), QStringLiteral("v2"));
    }

    void clearRetiresEveryPooledRow()
    {
        // 探针要"把卡全部换一遍"（`--card-attachments-probe` 的展开态重建）：整池退役。
        Fixture fx;
        RowHost host(&fx.layout);
        QPointer<QLabel> first = makeRow(QStringLiteral("a"));
        QPointer<QLabel> second = makeRow(QStringLiteral("b"));
        host.beginRound();
        fx.layout.addWidget(host.claim(QStringLiteral("a"), [&]() { return first.data(); }));
        fx.layout.addWidget(host.claim(QStringLiteral("b"), [&]() { return second.data(); }));
        QCOMPARE(host.pooledCount(), 2);

        host.clear();
        QCOMPARE(host.pooledCount(), 0);
        QVERIFY(first->isHidden() && second->isHidden());
        QVERIFY(first->parent() == nullptr);
        QTest::qWait(20);
        QVERIFY(first.isNull() && second.isNull());
    }

    void emptyKeyIsNotPooled()
    {
        // 空主键 = 一次性行：不参与复用、也不归 clear() 管（时间线只用非空键）。
        Fixture fx;
        RowHost host(&fx.layout);
        QLabel *one = static_cast<QLabel *>(host.claim(QString(), []() { return makeRow(QStringLiteral("one")); }));
        QLabel *two = static_cast<QLabel *>(host.claim(QString(), []() { return makeRow(QStringLiteral("two")); }));
        QVERIFY(one != two);
        QCOMPARE(host.pooledCount(), 0);
        QVERIFY(host.pooledKeys().isEmpty());
        delete one;
        delete two;
    }

    void reorderAfterTakeAllKeepsRequestedOrder()
    {
        // 复刻时间线的用法：**先把布局清空（takeAt），再按新顺序挂回**。
        // 这是排序 bug（ADR-0013：点排序后第一项不动、还出现重复）的回归测试——
        // 直接对已在布局里的复用控件调 `addWidget`，在 Qt 里不一定按调用顺序重排，
        // 于是"顺序没变"的那一行留在原位、别的行挤过来。
        Fixture fx;
        RowHost host(&fx.layout);
        QHash<QString, QLabel *> built;

        const auto showInOrder = [&](const QStringList &keys) {
            host.beginRound();
            // 清空布局项（只摘布局项，控件不销毁）——与 TimelineWindow::rebuildList 一致
            while (fx.layout.count() > 0) {
                delete fx.layout.takeAt(0);
            }
            for (const QString &key : keys) {
                QLabel *row = static_cast<QLabel *>(host.claim(key, [&]() {
                    QLabel *created = makeRow(key);
                    built.insert(key, created);
                    return created;
                }));
                fx.layout.addWidget(row);
            }
            host.hideUnclaimed();
        };

        showInOrder({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")});
        QCOMPARE(rowTexts(fx.layout),
                 (QStringList{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}));

        // 完全反过来：控件实例必须是同一批（复用），顺序必须是新的
        showInOrder({QStringLiteral("c"), QStringLiteral("b"), QStringLiteral("a")});
        QCOMPARE(rowTexts(fx.layout),
                 (QStringList{QStringLiteral("c"), QStringLiteral("b"), QStringLiteral("a")}));
        QCOMPARE(built.size(), 3); // 没有重建
        QCOMPARE(built.value(QStringLiteral("a"))->text(), QStringLiteral("a")); // 且没有串行
    }

    /// 目标页的子卡片是**裸 `addWidget`** 挂的（`GoalCard::addChildCard`），所以这条得问 Qt
    /// 本身：对已经在布局里的控件再调一次 `addWidget`，它到底会不会移到末尾？
    /// 这条决定"兄弟也排"（ADR-0029 第 5 条）在**已存在的**卡片上生不生效——首次挂载总是按
    /// 调用顺序追加，差别只在"顺序变了以后"。
    void plainReAddOnLaidOutWidgetsMovesToEnd()
    {
        Fixture fx;
        QLabel a(QStringLiteral("a"));
        QLabel b(QStringLiteral("b"));
        fx.layout.addWidget(&a);
        fx.layout.addWidget(&b);
        QCOMPARE(rowTexts(fx.layout), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));

        // 反过来再挂一遍、**不清空布局** —— 目标页子卡片就是这么重挂的
        fx.layout.addWidget(&b);
        fx.layout.addWidget(&a);
        QCOMPARE(rowTexts(fx.layout).size(), 2); // 不能挂成 4 项
        QCOMPARE(rowTexts(fx.layout), (QStringList{QStringLiteral("b"), QStringLiteral("a")}));
    }

    void scrollHelpersFindTheOuterScrollArea()
    {
        Fixture fx;
        auto *bar = fx.area.verticalScrollBar();
        QVERIFY(bar != nullptr);
        QVERIFY2(bar->maximum() > 0, "夹具应当有滚动范围");

        const int middle = bar->maximum() / 2;
        bar->setValue(middle);
        QCOMPARE(RowHost::scrollValueOf(&fx.target), middle);
        RowHost::setScrollValueOf(&fx.target, 0);
        QCOMPARE(bar->value(), 0);

        QLabel orphan; // 不在滚动区里：存/取都是 no-op
        QCOMPARE(RowHost::scrollValueOf(&orphan), 0);
        RowHost::setScrollValueOf(&orphan, 5);
    }

    void emptyHostDoesNotCrash()
    {
        RowHost host; // 没设 layout
        host.beginRound();
        host.hideUnclaimed();
        host.retireNow(nullptr);
        host.clear();
        QCOMPARE(host.pooledCount(), 0);
    }
};

QTEST_MAIN(RowHostTest)
#include "RowHostTest.moc"
