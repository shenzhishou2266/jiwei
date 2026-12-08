// 「与昨天相比」文案与配色口径的测试。
//
// 覆盖的是四份复制粘贴合并成一处之后**最容易再漂移**的东西：两族的文案外壳（"比昨天多
// N 个" vs "较昨天 +N.Nh"）、零差值的"持平"分支、以及正负各配哪个颜色角色。
// 配色断言用 ThemeColor 角色而不是 QColor 字面值——这样换主题不会让测试假失败。

#include "data/StatsDelta.h"

#include "theme/Theme.h"

#include <QTest>

namespace jiwei
{

class StatsDeltaTest : public QObject
{
    Q_OBJECT

private slots:
    // ---- 计数族 ----

    void countUp()
    {
        const StatsDelta delta = statsDelta(7, 4, StatsDeltaKind::Count);
        QCOMPARE(delta.count, 3);
        QCOMPARE(delta.text, QStringLiteral("比昨天多 3 个"));
        QCOMPARE(delta.role, ThemeColor::ChangePositive);
    }

    void countDown()
    {
        const StatsDelta delta = statsDelta(4, 7, StatsDeltaKind::Count);
        QCOMPARE(delta.count, -3);
        // 负号由外壳给，数字本身取绝对值
        QCOMPARE(delta.text, QStringLiteral("比昨天少 3 个"));
        QCOMPARE(delta.role, ThemeColor::StatusRed);
    }

    void countFlat()
    {
        const StatsDelta delta = statsDelta(5, 5, StatsDeltaKind::Count);
        QCOMPARE(delta.count, 0);
        QCOMPARE(delta.text, QStringLiteral("与昨天持平"));
        QCOMPARE(delta.role, ThemeColor::ChangePositive);
    }

    // ---- 时长族（整数重载：入参是秒，内部换算成小时）----

    void hoursUp()
    {
        const StatsDelta delta = statsDelta(7200, 3600, StatsDeltaKind::Hours);
        QCOMPARE(delta.hours, 1.0); // 7200s - 3600s = 1 小时
        QCOMPARE(delta.text, QStringLiteral("较昨天 +1.0h"));
        QCOMPARE(delta.role, ThemeColor::ChangePositive);
    }

    void hoursDown()
    {
        const StatsDelta delta = statsDelta(3600, 5400, StatsDeltaKind::Hours);
        QVERIFY(qAbs(delta.hours - (-0.5)) < 1e-9); // 3600s - 5400s = -0.5 小时
        QCOMPARE(delta.text, QStringLiteral("较昨天 -0.5h"));
        QCOMPARE(delta.role, ThemeColor::StatusRed);
    }

    /// 同一个 kind 的两条入参类型必须给出同一份文案（不一致会让"秒"被当成"小时"打出来）。
    void intAndDoubleOverloadsAgreeForHours()
    {
        const StatsDelta fromSeconds = statsDelta(7200, 3600, StatsDeltaKind::Hours);
        const StatsDelta fromHours = statsDelta(2.0, 1.0, StatsDeltaKind::Hours);
        QCOMPARE(fromSeconds.text, fromHours.text);
        QCOMPARE(fromSeconds.role, fromHours.role);
        QCOMPARE(fromSeconds.hours, fromHours.hours);
    }

    /// 时长族的"持平"文案与计数族一致（不带 +0.0h）。
    void hoursFlat()
    {
        const StatsDelta delta = statsDelta(3600, 3600, StatsDeltaKind::Hours);
        QCOMPARE(delta.text, QStringLiteral("与昨天持平"));
        QCOMPARE(delta.role, ThemeColor::ChangePositive);
    }

    // ---- 时长族（浮点重载：直接比小时数，这是统计页实际用的那条）----

    void hoursUpFromDoubles()
    {
        const StatsDelta delta = statsDelta(2.5, 1.0, StatsDeltaKind::Hours);
        QCOMPARE(delta.hours, 1.5);
        QCOMPARE(delta.text, QStringLiteral("较昨天 +1.5h"));
        QCOMPARE(delta.role, ThemeColor::ChangePositive);
    }

    void hoursDownFromDoubles()
    {
        const StatsDelta delta = statsDelta(1.0, 2.25, StatsDeltaKind::Hours);
        QCOMPARE(delta.text, QStringLiteral("较昨天 -1.3h")); // 1.25 保留一位 → 1.3
        QCOMPARE(delta.role, ThemeColor::StatusRed);
    }

    void hoursFlatFromDoubles()
    {
        const StatsDelta delta = statsDelta(3.0, 3.0, StatsDeltaKind::Hours);
        QCOMPARE(delta.hours, 0.0);
        QCOMPARE(delta.text, QStringLiteral("与昨天持平"));
    }

    // ---- 排版 ----

    void formatDeltaFollowsKind()
    {
        QCOMPARE(formatDelta(StatsDeltaKind::Count, 12), QStringLiteral("12"));
        QCOMPARE(formatDelta(StatsDeltaKind::Hours, 12), QStringLiteral("12.0"));
    }

    /// 恰好保留一位小数，且不带正负号（号由外壳给）。
    void formatDeltaHoursAlwaysOneDecimal()
    {
        QCOMPARE(formatDeltaHours(0.0), QStringLiteral("0.0"));
        QCOMPARE(formatDeltaHours(1.0), QStringLiteral("1.0"));
        QCOMPARE(formatDeltaHours(2.34), QStringLiteral("2.3"));
        QCOMPARE(formatDeltaHours(2.35), QStringLiteral("2.4"));
        QCOMPARE(formatDeltaHours(-1.5), QStringLiteral("1.5")); // 取绝对值
    }

    /// 只有"上升"与"下降"两种差值会用到负向色；"持平"永远是正向色。
    void roleOnlyDependsOnSign()
    {
        QCOMPARE(statsDelta(1, 0, StatsDeltaKind::Count).role, ThemeColor::ChangePositive);
        QCOMPARE(statsDelta(0, 1, StatsDeltaKind::Count).role, ThemeColor::StatusRed);
        QCOMPARE(statsDelta(0, 0, StatsDeltaKind::Count).role, ThemeColor::ChangePositive);
        QCOMPARE(statsDelta(0.1, 0.0, StatsDeltaKind::Hours).role, ThemeColor::ChangePositive);
        QCOMPARE(statsDelta(0.0, 0.1, StatsDeltaKind::Hours).role, ThemeColor::StatusRed);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::StatsDeltaTest)

#include "StatsDeltaTest.moc"
