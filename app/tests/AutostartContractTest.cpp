#include <QtTest>

#include "lifecycle/AutostartContract.h"

using namespace jiwei::lifecycle;

class AutostartContractTest : public QObject
{
    Q_OBJECT

private slots:
    void commandLineQuotesPathAndAddsArgument()
    {
        const QString command =
            autostartCommandLine(QStringLiteral("D:/工作 目录/积微/积微.exe"));
        QVERIFY(command.startsWith(QLatin1Char('"')));
        QVERIFY(command.contains(QStringLiteral("积微.exe")));
        QVERIFY(command.endsWith(QStringLiteral(" --autostart")));
        // 反斜杠：Windows 命令行口径
        QVERIFY(!command.contains(QLatin1Char('/')));
    }

    void extractsQuotedExecutable()
    {
        QCOMPARE(autostartExecutableFromCommandLine(
                     QStringLiteral("\"C:\\Program Files\\积微\\积微.exe\" --autostart")),
                 QStringLiteral("C:\\Program Files\\积微\\积微.exe"));
        QCOMPARE(autostartExecutableFromCommandLine(QStringLiteral("no quotes")), QString());
    }

    void pathComparisonIsCaseInsensitive()
    {
        QVERIFY(autostartCommandMatches(QStringLiteral("\"C:\\Apps\\JiWei.exe\" --autostart"),
                                        QStringLiteral("c:/apps/jiwei.exe")));
        QVERIFY(!autostartCommandMatches(QStringLiteral("\"C:\\Apps\\Old.exe\" --autostart"),
                                         QStringLiteral("C:\\Apps\\New.exe")));
    }

    void decodesStartupApprovedFirstByte_data()
    {
        QTest::addColumn<int>("first");
        QTest::addColumn<int>("expected");
        QTest::newRow("disabled 03") << 0x03 << int(StartupApprovedState::Disabled);
        QTest::newRow("enabled 02") << 0x02 << int(StartupApprovedState::Enabled);
        QTest::newRow("enabled 06") << 0x06 << int(StartupApprovedState::Enabled);
        QTest::newRow("unknown 00") << 0x00 << int(StartupApprovedState::Unknown);
        QTest::newRow("unknown 07") << 0x07 << int(StartupApprovedState::Unknown);
    }

    void decodesStartupApprovedFirstByte()
    {
        QFETCH(int, first);
        QFETCH(int, expected);
        QByteArray bytes(12, '\0');
        bytes[0] = char(first);
        QCOMPARE(int(decodeStartupApproved(bytes)), expected);
        QCOMPARE(int(decodeStartupApproved(QByteArray())), int(StartupApprovedState::Unknown));
    }

    void reconcileTable()
    {
        using S = AutostartStatus;
        using A = AutostartAction;
        using P = StartupApprovedState;

        auto result = reconcileAutostart(false, false, false, P::Unknown);
        QCOMPARE(result.status, S::Off);
        QCOMPARE(result.action, A::None);

        result = reconcileAutostart(false, true, false, P::Unknown);
        QCOMPARE(result.status, S::Off);
        QCOMPARE(result.action, A::RemoveValue);

        result = reconcileAutostart(true, false, false, P::Unknown);
        QCOMPARE(result.status, S::Missing);
        QCOMPARE(result.action, A::None);

        result = reconcileAutostart(true, true, false, P::Unknown);
        QCOMPARE(result.status, S::Stale);
        QCOMPARE(result.action, A::RewriteValue);

        result = reconcileAutostart(true, true, true, P::Disabled);
        QCOMPARE(result.status, S::Disabled);
        QCOMPARE(result.action, A::None);

        result = reconcileAutostart(true, true, true, P::Enabled);
        QCOMPARE(result.status, S::On);
        QCOMPARE(result.action, A::None);
    }

    void developmentBuildIsRecognised()
    {
        QVERIFY(isDevelopmentBuild(QStringLiteral("D:/repo/build/win-release/app/Release/jiwei.exe")));
        QVERIFY(isDevelopmentBuild(QStringLiteral("D:/apps/jiwei.exe")));
        QVERIFY(!isDevelopmentBuild(QStringLiteral("D:/apps/积微/积微.exe")));
    }
};

QTEST_MAIN(AutostartContractTest)
#include "AutostartContractTest.moc"
