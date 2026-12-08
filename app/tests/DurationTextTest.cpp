// 时长文案的单元测试：小时口径（本仓库）与核心给的复合时长口径（经 FFI）。
//
// 这个测试存在的直接理由：`formatHours` 曾在统计页与报表窗里**逐字重复两份**，
// 而它那条"恰好 0 显示 `"0"` 而不是 `"0.0"`"的口径看起来像随手写的、特别容易被"顺手改好"
// （谁都会觉得 `0.0` 更一致）。收成一处之后，用测试把口径钉住。
#include <QtTest>

#include "durationtext.h"

using namespace jiwei;

class DurationTextTest : public QObject
{
    Q_OBJECT

private slots:
    // ---- 小时口径----

    void zeroHoursPrintsBareZero()
    {
        // **这是口径，不是巧合**：统计页/报表的"0 小时"位置很密（月报、目标行），
        // 多一个小数点会明显变吵。改成 QString::number(h, 'f', 1) 会让这条失败。
        QCOMPARE(formatHours(0.0), QStringLiteral("0"));
        QCOMPARE(formatHoursWithUnit(0.0), QStringLiteral("0 h"));
        // 负零同样算零（hours == 0.0 为真）
        QCOMPARE(formatHours(-0.0), QStringLiteral("0"));
    }

    void nonZeroHoursKeepOneDecimal()
    {
        QCOMPARE(formatHours(12.5), QStringLiteral("12.5"));
        QCOMPARE(formatHours(1.0), QStringLiteral("1.0"));   // 整数值也带一位小数
        QCOMPARE(formatHours(0.04), QStringLiteral("0.0"));  // 四舍五入到一位
        QCOMPARE(formatHours(0.05), QStringLiteral("0.1"));
        QCOMPARE(formatHours(1.25), QStringLiteral("1.3"));  // 不引入额外的舍入规则
        QCOMPARE(formatHoursWithUnit(12.5), QStringLiteral("12.5 h"));
    }

    void secondsToHoursMatchesTheOldInlineMath()
    {
        // 调用方此前到处写 `x / 3600.0`；这里钉住换算本身（含整数除法陷阱：
        // 若是 `x / 3600` 则 3599 会给出 0 小时）
        QCOMPARE(secondsToHours(3600), 1.0);
        QCOMPARE(secondsToHours(3599), 3599.0 / 3600.0);
        QVERIFY(secondsToHours(3599) > 0.0);
        QCOMPARE(formatHoursWithUnit(secondsToHours(1800)), QStringLiteral("0.5 h"));
        // 不足 0.05 小时（180 秒 = 0.05 h，四舍五入到 0.1）显示 0.0 h，但**不**退化成裸 "0"
        // ——那不是"恰好零"。也就是说 `"0.0 h"` 与 `"0 h"` 两种文案都可能出现，别想着合并。
        QCOMPARE(formatHoursWithUnit(secondsToHours(90)), QStringLiteral("0.0 h"));
        QCOMPARE(formatHoursWithUnit(secondsToHours(180)), QStringLiteral("0.1 h"));
    }

    // ---- 播放时间（视频缩略图的时长徽标 / 播放窗的进度文案）----

    void mediaTimePrintsMinutesAndSeconds()
    {
        // 不足一小时只出 mm:ss，且秒**补零**（"1:05" 而不是 "1:5"）
        QCOMPARE(formatMediaTime(0), QStringLiteral("0:00"));
        QCOMPARE(formatMediaTime(6 * 1000), QStringLiteral("0:06"));
        QCOMPARE(formatMediaTime(65 * 1000), QStringLiteral("1:05"));
        QCOMPARE(formatMediaTime(59 * 60 * 1000 + 59 * 1000), QStringLiteral("59:59"));
        // 毫秒截断（不是四舍五入）：播放器的进度文案与角标用的是"已经在播的第几秒"
        QCOMPARE(formatMediaTime(1999), QStringLiteral("0:01"));
    }

    void mediaTimeAddsHoursOnlyWhenNeeded()
    {
        QCOMPARE(formatMediaTime(3600 * 1000), QStringLiteral("1:00:00"));
        QCOMPARE(formatMediaTime((3600 + 2 * 60 + 3) * 1000), QStringLiteral("1:02:03"));
        QCOMPARE(formatMediaTime(10 * 3600 * 1000 + 5 * 60 * 1000 + 7 * 1000),
                 QStringLiteral("10:05:07"));
    }

    /// **时长未知不是 0**：`--:--` 与 `"0:00"` 是两件事——后者会被读成"这个视频长度为 0"，
    /// 而它其实只是解码器还没报出来（卡片上回落成图标时角标显示的就是它）。
    void unknownMediaTimeIsNotZero()
    {
        QCOMPARE(formatMediaTime(-1), QStringLiteral("--:--"));
        QCOMPARE(formatMediaTime(-12345), QStringLiteral("--:--"));
        QVERIFY(formatMediaTime(-1) != formatMediaTime(0));
    }

    // ---- 核心给的复合时长（经 FFI）----

    void coreShortTextIsEmptyForZero()
    {
        // 短文案零时长给空串（调用方据此隐藏徽标），不是 "0s"
        QCOMPARE(formatDurationShort(0), QString());
        QCOMPARE(formatDurationShort(120), QStringLiteral("2m"));
        QCOMPARE(formatDurationShort(3 * 3600 + 60), QStringLiteral("3h 1m"));
    }

    void coreLongTextNeverEmpty()
    {
        QCOMPARE(formatDurationLong(0), QStringLiteral("0s"));
        QCOMPARE(formatDurationLong(3661), QStringLiteral("1h 1m 1s"));
    }
};

QTEST_MAIN(DurationTextTest)
#include "DurationTextTest.moc"
