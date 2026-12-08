// 真注册表集成测试（ADR-0145）：只写唯一测试值名，`cleanupTestCase` 兜底清理。
// 不碰用户的 `积微` 值，也不改 StartupApproved。
#include <QtTest>

#include "lifecycle/Autostart.h"

using namespace jiwei::lifecycle;

class AutostartRegistryTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_valueName = QStringLiteral("jiwei-autostart-test-%1").arg(QCoreApplication::applicationPid());
        Autostart autostart(m_valueName);
        QString error;
        QVERIFY2(autostart.remove(&error), qPrintable(error));
    }

    void cleanupTestCase()
    {
        Autostart autostart(m_valueName);
        QString error;
        autostart.remove(&error);
    }

    void writesReadsAndRemovesValue()
    {
        Autostart autostart(m_valueName);
        const QString exe = QStringLiteral("C:/工作 目录/积微/积微.exe");
        const QString command = autostartCommandLine(exe);
        QString error;
        QVERIFY2(autostart.write(command, &error), qPrintable(error));

        const AutostartEntry entry = autostart.read();
        QVERIFY(entry.present);
        QCOMPARE(entry.commandLine, command);
        QVERIFY(autostartCommandMatches(entry.commandLine, exe));

        QVERIFY2(autostart.remove(&error), qPrintable(error));
        QVERIFY(!autostart.read().present);
    }

    void reconcileRemovesValueWhenSettingIsOff()
    {
        Autostart autostart(m_valueName);
        QString error;
        QVERIFY2(autostart.writeCurrentExe(&error), qPrintable(error));
        QVERIFY(autostart.read().present);

        const AutostartStatus status =
            autostart.reconcileAtStartup(false, Autostart::currentExePath(), &error);
        QCOMPARE(status, AutostartStatus::Off);
        QVERIFY(!autostart.read().present);
    }

    void reconcileRewritesStalePath()
    {
        Autostart autostart(m_valueName);
        QString error;
        QVERIFY2(autostart.write(QStringLiteral("\"C:\\Old\\积微.exe\" --autostart"), &error),
                 qPrintable(error));
        const AutostartStatus before =
            autostart.status(true, Autostart::currentExePath());
        QCOMPARE(before, AutostartStatus::Stale);

        const AutostartStatus after =
            autostart.reconcileAtStartup(true, Autostart::currentExePath(), &error);
        QCOMPARE(after, AutostartStatus::On);
        QVERIFY(autostartCommandMatches(autostart.read().commandLine,
                                        Autostart::currentExePath()));
    }

    void missingValueIsReportedNotSilentlyRewritten()
    {
        Autostart autostart(m_valueName);
        QString error;
        QVERIFY2(autostart.remove(&error), qPrintable(error));
        QCOMPARE(autostart.status(true, Autostart::currentExePath()), AutostartStatus::Missing);
        const AutostartStatus status =
            autostart.reconcileAtStartup(true, Autostart::currentExePath(), &error);
        QCOMPARE(status, AutostartStatus::Missing);
        QVERIFY(!autostart.read().present);
    }

private:
    QString m_valueName;
};

QTEST_MAIN(AutostartRegistryTest)
#include "AutostartRegistryTest.moc"
