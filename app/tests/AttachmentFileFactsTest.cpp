// 一轮事实表（ADR-0052 / 架构审查 07）：同一轮同一个绝对位置只量一次，出轮即清。
//
// 分析板刷新现在与时间线共用 `RoundFacts`；这条测试钉住它的两个边界：
//   * 轮内第二次读同一路径不再量盘（`measured=false`）；
//   * 作用域退出后表清空，下一次读重新量（不是会话缓存）。
#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QtTest>

#include "windows/AttachmentFileFacts.h"

using namespace jiwei::attachment_file_facts;

class AttachmentFileFactsTest : public QObject
{
    Q_OBJECT

private slots:
    void missingFileIsNotPresent();
    void roundMeasuresEachPathOnceAndClearsOnEnd();
    void outsideRoundGetStillMeasuresEveryTime();
};

void AttachmentFileFactsTest::missingFileIsNotPresent()
{
    const Facts facts = measure(QStringLiteral("this-file-does-not-exist-07.txt"));
    QVERIFY(!facts.exists);
    // 不存在没有"大小"这回事：写 -1，呈现成 `--`，不是 `0 B`。
    QCOMPARE(facts.size, qint64(-1));
}

void AttachmentFileFactsTest::roundMeasuresEachPathOnceAndClearsOnEnd()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("a.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("hello");
    file.close();

    RoundFacts round;
    {
        RoundFacts::Scope scope{round};
        QVERIFY(round.active());

        bool measured = false;
        const Facts first = round.get(path, &measured);
        QVERIFY(first.exists);
        QCOMPARE(first.size, qint64(5));
        QVERIFY(measured);

        // 同一轮同一路径：命中表，不再量盘。
        const Facts second = round.get(path, &measured);
        QVERIFY(second.exists);
        QCOMPARE(second.size, qint64(5));
        QVERIFY(!measured);
    }
    QVERIFY(!round.active());

    // 出轮即清：下一次读重新量。
    bool measured = false;
    const Facts afterRound = round.get(path, &measured);
    QVERIFY(afterRound.exists);
    QVERIFY(measured);
}

void AttachmentFileFactsTest::outsideRoundGetStillMeasuresEveryTime()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("b.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
    file.close();

    RoundFacts round;
    QVERIFY(!round.active());
    bool measured = false;
    QVERIFY(round.get(path, &measured).exists);
    QVERIFY(measured);
    // 轮外没有表可命中：再读一次仍然量盘（调用方不必区分有没有开轮）。
    QVERIFY(round.get(path, &measured).exists);
    QVERIFY(measured);
}

QTEST_MAIN(AttachmentFileFactsTest)
#include "AttachmentFileFactsTest.moc"
