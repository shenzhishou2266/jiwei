// 探针参数一次解析（`probes/ProbeArgs`）的接缝测试。
//
// 它守的是"解析口径"本身：`runProbes` 现在用 `has` / `indexOf` / `value` 取代了 153 处
// `QStringList::contains` / `indexOf`，语义必须与原来**逐字一致**，否则某个探针会在
// 少一个参数、或多一个 `--flag` 时悄悄走到另一条分支（这些分支通常返回 -1，表现为"没反应"）。
#include "probes/ProbeArgs.h"

#include <QStringList>
#include <QtTest>

using namespace jiwei::probes;

class ProbeArgsTest : public QObject
{
    Q_OBJECT

private slots:
    void indexesFlagsAndFindsValues()
    {
        const QStringList raw{QStringLiteral("jiwei.exe"), QStringLiteral("--show"),
                              QStringLiteral("timeline"), QStringLiteral("--page"),
                              QStringLiteral("stats"), QStringLiteral("--dark")};
        const ProbeArgs args(raw);

        QVERIFY(args.has(QStringLiteral("--show")));
        QCOMPARE(args.indexOf(QStringLiteral("--show")), 1);
        QCOMPARE(args.value(QStringLiteral("--show")), QStringLiteral("timeline"));

        QCOMPARE(args.indexOf(QStringLiteral("--page")), 3);
        QCOMPARE(args.value(QStringLiteral("--page")), QStringLiteral("stats"));

        // 后面紧跟另一个 flag：没有值（原来那一圈 `!startsWith("--")` 的判据）。
        QCOMPARE(args.indexOf(QStringLiteral("--dark")), 5);
        QCOMPARE(args.value(QStringLiteral("--dark")), QString());
    }

    void repeatedFlagKeepsFirstPosition()
    {
        const QStringList raw{QStringLiteral("--show"), QStringLiteral("board"),
                              QStringLiteral("--show"), QStringLiteral("timeline")};
        const ProbeArgs args(raw);
        QCOMPARE(args.indexOf(QStringLiteral("--show")), 0);
        QCOMPARE(args.value(QStringLiteral("--show")), QStringLiteral("board"));
    }

    void flagAtEndHasNoValue()
    {
        const QStringList raw{QStringLiteral("--probe-list")};
        const ProbeArgs args(raw);
        QVERIFY(args.has(QStringLiteral("--probe-list")));
        QCOMPARE(args.value(QStringLiteral("--probe-list")), QString());
    }

    void unknownFlagIsAbsent()
    {
        const ProbeArgs args({QStringLiteral("--show"), QStringLiteral("board")});
        QVERIFY(!args.has(QStringLiteral("--page")));
        QCOMPARE(args.indexOf(QStringLiteral("--page")), -1);
        QCOMPARE(args.value(QStringLiteral("--page")), QString());
    }

    /// 与 `QStringList::indexOf` 同一语义：每个 token 的首个位置必须对得上。
    void matchesQStringListIndexOf()
    {
        const QStringList raw{QStringLiteral("jiwei.exe"), QStringLiteral("--debug-analysis-board"),
                              QStringLiteral("report.txt"), QStringLiteral("--show"),
                              QStringLiteral("board"), QStringLiteral("--debug-analysis-board"),
                              QStringLiteral("report2.txt")};
        const ProbeArgs args(raw);
        for (const QString &token : raw) {
            if (!token.startsWith(QLatin1String("--"))) {
                continue; // 这一层只索引 flag；普通参数按位置取，不进表
            }
            QCOMPARE(args.indexOf(token), raw.indexOf(token));
            QCOMPARE(args.has(token), raw.contains(token));
        }
        QCOMPARE(args.list(), raw);
    }

    void emptyArgumentsAreSafe()
    {
        const ProbeArgs args({});
        QVERIFY(!args.has(QStringLiteral("--show")));
        QCOMPARE(args.indexOf(QStringLiteral("--show")), -1);
        QCOMPARE(args.value(QStringLiteral("--show")), QString());
        QVERIFY(args.list().isEmpty());
    }
};

QTEST_APPLESS_MAIN(ProbeArgsTest)

#include "ProbeArgsTest.moc"
