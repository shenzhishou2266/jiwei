#include <QtTest>

#include "update/UpdatePolicy.h"

using namespace jiwei::update;

namespace
{
UpdateManifest manifest(const QString &version, bool revoked = false)
{
    UpdateManifest value;
    value.version = version;
    value.notes = QStringLiteral("说明");
    value.publishedAt = QStringLiteral("2026-11-01T10:00:00Z");
    value.revoked = revoked;
    return value;
}
} // namespace

class UpdatePolicyTest : public QObject
{
    Q_OBJECT

private slots:
    void idleUntilFirstCheck()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        QCOMPARE(policy.status().state, UpdateState::Idle);
        QVERIFY(!policy.hasRedDot());
    }

    void startupCheckWaitsThirtySeconds()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        const qint64 start = 1'000;
        QVERIFY(!policy.shouldCheckAtStartup(start + 29, start, true));
        QVERIFY(policy.shouldCheckAtStartup(start + 30, start, true));
        QVERIFY(!policy.shouldCheckAtStartup(start + 30, start, false));
    }

    void startupCheckSkipsWhenRecentSuccess()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        const qint64 now = 200'000;
        policy.restore(now - 100, now - 100, QString(), true);
        QVERIFY(!policy.shouldCheckAtStartup(now, now - 1'000, true));
        policy.restore(now - 100, now - kCheckIntervalSeconds - 1, QString(), true);
        QVERIFY(policy.shouldCheckAtStartup(now, now - 1'000, true));
    }

    void tickUsesWallClockFromLastAttempt()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.restore(1'000, 1'000, QString(), true);
        QVERIFY(!policy.shouldCheckOnTick(1'000 + kCheckIntervalSeconds - 1, true));
        QVERIFY(policy.shouldCheckOnTick(1'000 + kCheckIntervalSeconds, true));
        // 休眠跨过：不是"定时器响了几次"，是墙钟差
        QVERIFY(policy.shouldCheckOnTick(1'000 + 3 * kCheckIntervalSeconds, true));
        QVERIFY(!policy.shouldCheckOnTick(1'000 + 3 * kCheckIntervalSeconds, false));
    }

    void eightStatesAreReachable()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        QCOMPARE(policy.status().state, UpdateState::Idle);

        policy.beginCheck(100);
        QCOMPARE(policy.status().state, UpdateState::Checking);

        policy.succeed(manifest(QStringLiteral("0.1.0")), 200);
        QCOMPARE(policy.status().state, UpdateState::UpToDate);

        policy.succeed(manifest(QStringLiteral("0.2.0")), 300);
        QCOMPARE(policy.status().state, UpdateState::UpdateAvailable);
        QVERIFY(policy.hasRedDot());

        policy.skipCurrent();
        QCOMPARE(policy.status().state, UpdateState::Skipped);
        QVERIFY(!policy.hasRedDot());

        policy.unskip();
        QCOMPARE(policy.status().state, UpdateState::UpdateAvailable);

        policy.succeed(manifest(QStringLiteral("0.2.0"), true), 400);
        QCOMPARE(policy.status().state, UpdateState::Revoked);
        QVERIFY(!policy.hasRedDot());

        policy.noRelease(500);
        QCOMPARE(policy.status().state, UpdateState::NoRelease);

        UpdatePolicy failed(QStringLiteral("0.1.0"));
        failed.fail(QStringLiteral("网络超时"), 100);
        QCOMPARE(failed.status().state, UpdateState::Failed);
        QCOMPARE(failed.status().error, QStringLiteral("网络超时"));
    }

    void higherVersionBreaksSkip()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.succeed(manifest(QStringLiteral("0.2.0")), 100);
        policy.skipCurrent();
        QCOMPARE(policy.status().state, UpdateState::Skipped);
        policy.succeed(manifest(QStringLiteral("0.3.0")), 200);
        QCOMPARE(policy.status().state, UpdateState::UpdateAvailable);
        QVERIFY(policy.hasRedDot());
    }

    void failureKeepsLastKnownUpdate()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.succeed(manifest(QStringLiteral("0.2.0")), 100);
        policy.fail(QStringLiteral("无法连接更新服务器"), 200);
        QCOMPARE(policy.status().state, UpdateState::UpdateAvailable);
        QCOMPARE(policy.status().version, QStringLiteral("0.2.0"));
        QVERIFY(policy.status().failureNote.contains(QStringLiteral("无法连接更新服务器")));
        QVERIFY(policy.hasRedDot());
    }

    void failureWithoutResultShowsFailed()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.succeed(manifest(QStringLiteral("0.1.0")), 100);
        policy.fail(QStringLiteral("网络超时"), 200);
        QCOMPARE(policy.status().state, UpdateState::UpToDate);
        QVERIFY(policy.status().failureNote.contains(QStringLiteral("网络超时")));
    }

    void redDotClearsOnAboutAndRelightsOnlyForHigherVersion()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.succeed(manifest(QStringLiteral("0.2.0")), 100);
        QVERIFY(policy.hasRedDot());
        policy.markAboutSeen();
        QVERIFY(!policy.hasRedDot());

        // 同一版本再查：不再亮
        policy.succeed(manifest(QStringLiteral("0.2.0")), 200);
        QVERIFY(!policy.hasRedDot());

        // 更高版本：再亮
        policy.succeed(manifest(QStringLiteral("0.3.0")), 300);
        QVERIFY(policy.hasRedDot());
    }

    void manualCheckResetsWindow()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.restore(1'000, 1'000, QString(), true);
        policy.beginCheck(2'000);
        policy.succeed(manifest(QStringLiteral("0.1.0")), 2'000);
        QCOMPARE(policy.lastAttemptAt(), qint64(2'000));
        QCOMPARE(policy.lastSuccessAt(), qint64(2'000));
        QVERIFY(!policy.shouldCheckOnTick(2'000 + 100, true));
    }

    void externalSkipVersionIsReflected()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.succeed(manifest(QStringLiteral("0.2.0")), 100);
        policy.restore(100, 100, QStringLiteral("0.2.0"), true);
        QCOMPARE(policy.status().state, UpdateState::Skipped);
        policy.restore(100, 100, QString(), true);
        QCOMPARE(policy.status().state, UpdateState::UpdateAvailable);
    }

    void skipOnlyAppliesToAvailable()
    {
        UpdatePolicy policy(QStringLiteral("0.1.0"));
        policy.skipCurrent(); // Idle：没有可跳过的版本，不动
        QCOMPARE(policy.status().state, UpdateState::Idle);
        QCOMPARE(policy.skippedVersion(), QString());
    }
};

QTEST_MAIN(UpdatePolicyTest)
#include "UpdatePolicyTest.moc"
