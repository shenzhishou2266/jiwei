#include <QtTest>

#include "lifecycle/ClosePolicy.h"

using namespace jiwei;
using namespace jiwei::lifecycle;

class ClosePolicyTest : public QObject
{
    Q_OBJECT

private slots:
    void trayIsCreatedForTrayBehaviorOrAutostartSession()
    {
        QVERIFY(shouldCreateTray(CloseBehavior::Tray, false));
        QVERIFY(shouldCreateTray(CloseBehavior::Tray, true));
        QVERIFY(!shouldCreateTray(CloseBehavior::Exit, false));
        QVERIFY(shouldCreateTray(CloseBehavior::Exit, true));
    }

    void closeActionDependsOnlyOnBehavior()
    {
        QCOMPARE(closeAction(CloseBehavior::Tray), CloseAction::HideToTray);
        QCOMPARE(closeAction(CloseBehavior::Exit), CloseAction::ExitProcess);
    }

    void trayHintOnlyOnceAndOnlyInTrayMode()
    {
        QVERIFY(shouldShowTrayHint(CloseBehavior::Tray, false, false));
        QVERIFY(!shouldShowTrayHint(CloseBehavior::Tray, true, false));
        QVERIFY(!shouldShowTrayHint(CloseBehavior::Exit, false, false));
        QVERIFY(!shouldShowTrayHint(CloseBehavior::Tray, false, true));
    }
};

QTEST_MAIN(ClosePolicyTest)
#include "ClosePolicyTest.moc"
