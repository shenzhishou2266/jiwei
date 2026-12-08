#include <QtTest>

#include "lifecycle/SingleInstanceArgs.h"

using namespace jiwei::lifecycle;

class SingleInstanceArgsTest : public QObject
{
    Q_OBJECT

private slots:
    void probeFlagsBypassSingleInstance_data()
    {
        QTest::addColumn<QStringList>("arguments");
        QTest::newRow("show") << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--show")};
        QTest::newRow("grab") << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--grab-page")};
        QTest::newRow("probe") << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--probe-list")};
        QTest::newRow("probe prefix")
            << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--probe-sound-slots")};
        QTest::newRow("debug prefix")
            << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--debug-close-policy")};
        QTest::newRow("diagnose")
            << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--diagnose")};
        QTest::newRow("tray menu")
            << QStringList{QStringLiteral("jiwei.exe"), QStringLiteral("--tray-menu-shot")};
    }

    void probeFlagsBypassSingleInstance()
    {
        QFETCH(QStringList, arguments);
        QVERIFY(isProbeInvocation(arguments));
    }

    void normalInvocationDoesNotBypass()
    {
        QVERIFY(!isProbeInvocation({QStringLiteral("jiwei.exe")}));
        QVERIFY(!isProbeInvocation({QStringLiteral("jiwei.exe"), QStringLiteral("--page"),
                                    QStringLiteral("settings")}));
        QVERIFY(!isProbeInvocation(
            {QStringLiteral("jiwei.exe"), QStringLiteral("--autostart")}));
    }

    void buildsActivationFromArgs()
    {
        ActivationRequest request = activationFromArgs(
            {QStringLiteral("jiwei.exe"), QStringLiteral("--page"), QStringLiteral("settings")});
        QCOMPARE(request.page, QStringLiteral("settings"));
        QVERIFY(!request.autostart);
        QVERIFY(!request.timer);
        QVERIFY(!request.alarm);

        request = activationFromArgs({QStringLiteral("jiwei.exe"), QStringLiteral("--timer")});
        QVERIFY(request.timer);
        request = activationFromArgs({QStringLiteral("jiwei.exe"), QStringLiteral("--alarm")});
        QVERIFY(request.alarm);
        request = activationFromArgs({QStringLiteral("jiwei.exe"), QStringLiteral("--autostart")});
        QVERIFY(request.autostart);
    }

    void activationRoundTrip()
    {
        ActivationRequest request;
        request.page = QStringLiteral("settings");
        request.timer = true;
        request.autostart = false;
        const QByteArray payload = encodeActivation(request);
        ActivationRequest decoded;
        QVERIFY(decodeActivation(payload, decoded));
        QCOMPARE(decoded.page, request.page);
        QCOMPARE(decoded.timer, true);
        QCOMPARE(decoded.autostart, false);

        QVERIFY(!decodeActivation("not json", decoded));
        QVERIFY(!decodeActivation(R"({"type":"other"})", decoded));
    }

    void lockNameIsStableAcrossCaseAndSeparators()
    {
        const QString a = singleInstanceLockName(QStringLiteral("C:/Users/Me/AppData/积微/settings.json"));
        const QString b = singleInstanceLockName(QStringLiteral("c:\\users\\me\\appdata\\积微\\settings.json"));
        QCOMPARE(a, b);
        QVERIFY(a.startsWith(QStringLiteral("jiwei-single-")));
        QCOMPARE(a.size(), int(QStringLiteral("jiwei-single-").size()) + 16);

        const QString other =
            singleInstanceLockName(QStringLiteral("D:/Other/积微/settings.json"));
        QVERIFY(a != other);
    }

    void emptySettingsPathFallsBackToGenericConfig()
    {
        const QString name = singleInstanceLockName(QString());
        QVERIFY(name.startsWith(QStringLiteral("jiwei-single-")));
    }
};

QTEST_MAIN(SingleInstanceArgsTest)
#include "SingleInstanceArgsTest.moc"
