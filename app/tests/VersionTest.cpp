#include <QtTest>

#include "update/Version.h"

using namespace jiwei::update;

class VersionTest : public QObject
{
    Q_OBJECT

private slots:
    void parsesStrictThreePartVersions()
    {
        Version version;
        QVERIFY(parseVersion(QStringLiteral("0.1.0"), version));
        QCOMPARE(version.major, 0);
        QCOMPARE(version.minor, 1);
        QCOMPARE(version.patch, 0);
        QCOMPARE(versionToString(version), QStringLiteral("0.1.0"));
        QVERIFY(parseVersion(QStringLiteral("12.34.56"), version));
        QCOMPARE(versionToString(version), QStringLiteral("12.34.56"));
    }

    void rejectsMalformedVersions_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("empty") << QString();
        QTest::newRow("two parts") << QStringLiteral("1.2");
        QTest::newRow("four parts") << QStringLiteral("1.2.3.4");
        QTest::newRow("prerelease") << QStringLiteral("1.2.3-beta");
        QTest::newRow("leading zero") << QStringLiteral("01.2.3");
        QTest::newRow("negative") << QStringLiteral("1.-2.3");
        QTest::newRow("non numeric") << QStringLiteral("1.a.3");
        QTest::newRow("overflow") << QStringLiteral("999999999999999999999.0.0");
    }

    void rejectsMalformedVersions()
    {
        QFETCH(QString, text);
        Version version;
        QVERIFY(!parseVersion(text, version));
    }

    void comparesByNumericSegments()
    {
        QCOMPARE(compareVersionStrings(QStringLiteral("0.2.0"), QStringLiteral("0.1.9")), 1);
        QCOMPARE(compareVersionStrings(QStringLiteral("0.1.9"), QStringLiteral("0.2.0")), -1);
        QCOMPARE(compareVersionStrings(QStringLiteral("1.0.0"), QStringLiteral("1.0.0")), 0);
        QCOMPARE(compareVersionStrings(QStringLiteral("1.10.0"), QStringLiteral("1.9.9")), 1);
        // 任一侧非法：不提示更新
        QCOMPARE(compareVersionStrings(QStringLiteral("1.2"), QStringLiteral("1.0.0")), 0);
        QCOMPARE(compareVersionStrings(QStringLiteral("1.2.3"), QStringLiteral("bad")), 0);
    }
};

QTEST_MAIN(VersionTest)
#include "VersionTest.moc"
