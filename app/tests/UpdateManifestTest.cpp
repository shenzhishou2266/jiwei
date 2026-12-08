#include <QtTest>

#include "update/Manifest.h"

using namespace jiwei::update;

class UpdateManifestTest : public QObject
{
    Q_OBJECT

private slots:
    void parsesFullManifest()
    {
        UpdateManifest manifest;
        QString error;
        const auto result = parseUpdateManifest(
            R"({"version":"0.2.0","notes":"修复若干问题","published_at":"2026-11-01T10:00:00Z","revoked":false})",
            manifest, &error);
        QCOMPARE(result, ManifestParseError::None);
        QCOMPARE(manifest.version, QStringLiteral("0.2.0"));
        QCOMPARE(manifest.notes, QStringLiteral("修复若干问题"));
        QCOMPARE(manifest.publishedAt, QStringLiteral("2026-11-01T10:00:00Z"));
        QCOMPARE(manifest.revoked, false);
        QVERIFY(error.isEmpty());
    }

    void optionalFieldsMayBeMissing()
    {
        UpdateManifest manifest;
        QCOMPARE(parseUpdateManifest(R"({"version":"1.0.0"})", manifest),
                 ManifestParseError::None);
        QCOMPARE(manifest.notes, QString());
        QCOMPARE(manifest.publishedAt, QString());
        QCOMPARE(manifest.revoked, false);
    }

    void rejectsBadJson()
    {
        UpdateManifest manifest;
        QCOMPARE(parseUpdateManifest("{not json", manifest), ManifestParseError::InvalidJson);
    }

    void rejectsNonThreePartVersion()
    {
        UpdateManifest manifest;
        QCOMPARE(parseUpdateManifest(R"({"version":"1.2"})", manifest),
                 ManifestParseError::InvalidVersion);
        QCOMPARE(parseUpdateManifest(R"({"version":"1.2.3-rc1"})", manifest),
                 ManifestParseError::InvalidVersion);
        QCOMPARE(parseUpdateManifest(R"({"version":"1.02.3"})", manifest),
                 ManifestParseError::InvalidVersion);
    }

    void rejectsNotesOverSixteenKilobytes()
    {
        QByteArray notes(kMaxNotesBytes + 1, 'a');
        QByteArray body = QByteArray("{\"version\":\"1.0.0\",\"notes\":\"") + notes
                          + QByteArray("\"}");
        UpdateManifest manifest;
        QCOMPARE(parseUpdateManifest(body, manifest), ManifestParseError::NotesTooLarge);
    }

    void readsRevoked()
    {
        UpdateManifest manifest;
        QCOMPARE(parseUpdateManifest(R"({"version":"1.0.0","revoked":true})", manifest),
                 ManifestParseError::None);
        QVERIFY(manifest.revoked);
    }

    void rejectsWrongTypes()
    {
        UpdateManifest manifest;
        QCOMPARE(parseUpdateManifest(R"({"version":100})", manifest),
                 ManifestParseError::WrongType);
        QCOMPARE(parseUpdateManifest(R"({"version":"1.0.0","revoked":"yes"})", manifest),
                 ManifestParseError::WrongType);
    }
};

QTEST_MAIN(UpdateManifestTest)
#include "UpdateManifestTest.moc"
