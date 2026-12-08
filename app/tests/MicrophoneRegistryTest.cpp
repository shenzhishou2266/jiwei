// 麦克风登记处（票 04）：一个麦克风，同一时刻只有一个持有者。
#include "dictation/MicrophoneRegistry.h"

#include <QSignalSpy>
#include <QTest>

using namespace jiwei::microphone;

class MicrophoneRegistryTest : public QObject
{
    Q_OBJECT

private slots:
    void oneOwnerAtATime()
    {
        Registry &registry = Registry::instance();
        int first = 0;
        int second = 0;
        registry.release(&first);
        registry.release(&second);
        QVERIFY(registry.isFree());

        QSignalSpy changed(&registry, &Registry::ownerChanged);
        QVERIFY(registry.claim(&first, OwnerKind::Dictation));
        QCOMPARE(registry.owner(), &first);
        QCOMPARE(registry.kind(), OwnerKind::Dictation);

        // 别人持有：抢不到，owner 不变。
        QVERIFY(!registry.claim(&second, OwnerKind::Recording));
        QCOMPARE(registry.owner(), &first);

        // 不是 owner 的 release 是空操作。
        registry.release(&second);
        QCOMPARE(registry.owner(), &first);

        registry.release(&first);
        QVERIFY(registry.isFree());
        QVERIFY(registry.claim(&second, OwnerKind::Recording));
        QCOMPARE(registry.kind(), OwnerKind::Recording);
        registry.release(&second);
        QVERIFY(registry.isFree());

        // claim first / release first / claim second / release second
        QCOMPARE(changed.count(), 4);
    }

    /// 同一个 owner 再 claim 一次：成功，可以更新 kind（按钮从"录音"切到"听写"这类）。
    void sameOwnerCanUpdateKind()
    {
        Registry &registry = Registry::instance();
        int owner = 0;
        registry.release(&owner);
        QVERIFY(registry.claim(&owner, OwnerKind::Dictation));
        QVERIFY(registry.claim(&owner, OwnerKind::Recording));
        QCOMPARE(registry.kind(), OwnerKind::Recording);
        registry.release(&owner);
    }

    void nullOwnerIsRejected()
    {
        Registry &registry = Registry::instance();
        QVERIFY(!registry.claim(nullptr, OwnerKind::Dictation));
        QVERIFY(registry.isFree());
    }
};

QTEST_MAIN(MicrophoneRegistryTest)
#include "MicrophoneRegistryTest.moc"
