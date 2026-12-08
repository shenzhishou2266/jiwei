// 分析板存储：<dataPath>/boards/<goalId>.json 的读写删、原子写/备份、坏文件/坏路径。
#include "data/BoardStore.h"
#include "windows/BoardDataPath.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

namespace jiwei
{

namespace
{

BoardDocument sampleDocument(const QString &goalId, const QString &text)
{
    BoardDocument document;
    document.goalId = goalId;
    document.version = 1;
    BoardCard card;
    card.id = QStringLiteral("card-1");
    card.kind = BoardCardKind::Note;
    card.role = BoardCardRole::Conclusion;
    card.text = text;
    card.rect = QRectF(10, 20, 200, 80);
    document.cards.append(card);
    return document;
}

bool writeText(const QString &path, const QByteArray &text)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(text) == text.size();
}

QByteArray readAll(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class BoardStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void missingFileIsAnEmptyBoardNotAnError()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        const BoardLoadResult result = store.load(QStringLiteral("goal-1"));
        QVERIFY(result.ok);
        QVERIFY(!result.found);
        QVERIFY(result.error.isEmpty());
        QCOMPARE(result.document.goalId, QStringLiteral("goal-1"));
        QVERIFY(result.document.isEmpty());
    }

    void saveThenLoadRoundTrips()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("先补作品集"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        QVERIFY(document.updatedAt > 0);
        QVERIFY(QFile::exists(store.filePath(QStringLiteral("goal-1"))));

        const BoardLoadResult loaded = store.load(QStringLiteral("goal-1"));
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        QVERIFY(loaded.found);
        QCOMPARE(loaded.document.goalId, QStringLiteral("goal-1"));
        QCOMPARE(loaded.document.cards.size(), 1);
        QCOMPARE(loaded.document.cards.at(0).text, QStringLiteral("先补作品集"));
        QCOMPARE(loaded.document.updatedAt, document.updatedAt);
    }

    void secondSaveKeepsThePreviousVersionAsBak()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("第一版"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        document.cards[0].text = QStringLiteral("第二版");
        QVERIFY2(store.save(document, &error), qPrintable(error));

        const QString path = store.filePath(QStringLiteral("goal-1"));
        QVERIFY(QFile::exists(path + QStringLiteral(".bak")));
        QFile backup(path + QStringLiteral(".bak"));
        QVERIFY(backup.open(QIODevice::ReadOnly));
        const QJsonDocument backupJson = QJsonDocument::fromJson(backup.readAll());
        QVERIFY(backupJson.isObject());
        QString modelError;
        const BoardDocument previous = BoardDocument::fromJson(backupJson.object(), &modelError);
        QVERIFY2(modelError.isEmpty(), qPrintable(modelError));
        QCOMPARE(previous.cards.at(0).text, QStringLiteral("第一版"));
    }

    void unchangedSaveDoesNotRotateTheBackup()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("第一版"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        document.cards[0].text = QStringLiteral("第二版");
        QVERIFY2(store.save(document, &error), qPrintable(error));

        const QString path = store.filePath(QStringLiteral("goal-1"));
        QFile backup(path + QStringLiteral(".bak"));
        QVERIFY(backup.open(QIODevice::ReadOnly));
        const QByteArray backupBefore = backup.readAll();
        backup.close();

        // 内容与磁盘一致：不写主文件，也不把 .bak 从“第一版”滚成“第二版”。
        QVERIFY2(store.save(document, &error), qPrintable(error));
        QVERIFY(backup.open(QIODevice::ReadOnly));
        QCOMPARE(backup.readAll(), backupBefore);
    }

    void savedBytesAreExactlyOneSerialization()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("先补作品集"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        const QByteArray expected =
            QJsonDocument(document.toJson()).toJson(QJsonDocument::Indented);
        QCOMPARE(readAll(store.filePath(QStringLiteral("goal-1"))), expected);
    }

    void changedSaveSerializesOnceAndWritesOnce()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("第一版"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));

        document.cards[0].text = QStringLiteral("第二版");
        QVERIFY2(store.save(document, &error), qPrintable(error));
        const BoardSaveStats stats = store.lastSaveStats();
        QCOMPARE(stats.serializations, 1);
        QCOMPARE(stats.writes, 1);
        QCOMPARE(stats.noops, 0);
        QCOMPARE(stats.bytes, QFileInfo(store.filePath(QStringLiteral("goal-1"))).size());
    }

    void noopSaveAfterTheClockTicksWritesNothing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("第一版"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        document.cards[0].text = QStringLiteral("第二版");
        QVERIFY2(store.save(document, &error), qPrintable(error));

        const QString path = store.filePath(QStringLiteral("goal-1"));
        const QByteArray mainBefore = readAll(path);
        const QByteArray backupBefore = readAll(path + QStringLiteral(".bak"));

        // 时钟已经走过一秒，但内容没变：只推进 updatedAt 不得写主文件，也不得滚 .bak。
        document.updatedAt -= 5;
        const qint64 restoredUpdatedAt = document.updatedAt;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        const BoardSaveStats stats = store.lastSaveStats();
        QCOMPARE(stats.serializations, 1);
        QCOMPARE(stats.writes, 0);
        QCOMPARE(stats.noops, 1);
        QCOMPARE(document.updatedAt, restoredUpdatedAt);
        QCOMPARE(readAll(path), mainBefore);
        QCOMPARE(readAll(path + QStringLiteral(".bak")), backupBefore);
    }

    void removeDeletesMainAndBackup()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        BoardDocument document = sampleDocument(QStringLiteral("goal-1"), QStringLiteral("一"));
        QString error;
        QVERIFY2(store.save(document, &error), qPrintable(error));
        document.cards[0].text = QStringLiteral("二");
        QVERIFY2(store.save(document, &error), qPrintable(error));
        const QString path = store.filePath(QStringLiteral("goal-1"));
        QVERIFY(QFile::exists(path));
        QVERIFY(QFile::exists(path + QStringLiteral(".bak")));

        QVERIFY2(store.remove(QStringLiteral("goal-1"), &error), qPrintable(error));
        QVERIFY(!QFile::exists(path));
        QVERIFY(!QFile::exists(path + QStringLiteral(".bak")));
        QVERIFY(store.load(QStringLiteral("goal-1")).ok);
        QVERIFY(!store.load(QStringLiteral("goal-1")).found);
        QVERIFY(store.remove(QStringLiteral("goal-1"), &error));
    }

    void unsafeGoalIdsNeverReachTheFilesystem()
    {
        for (const QString &id : {QString(), QStringLiteral("."), QStringLiteral(".."),
                                  QStringLiteral("../x"), QStringLiteral("a/b"),
                                  QStringLiteral("a\\b"), QStringLiteral("a:b")}) {
            QVERIFY2(!BoardStore::isSafeGoalId(id), qPrintable(id));
        }
        QVERIFY(BoardStore::isSafeGoalId(QStringLiteral("global-goal")));
        QVERIFY(BoardStore::isSafeGoalId(QStringLiteral("0d1f1b2c-3a4b")));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        QVERIFY(store.filePath(QStringLiteral("../x")).isEmpty());
        QVERIFY(!store.load(QStringLiteral("../x")).ok);
        BoardDocument document = sampleDocument(QStringLiteral("../x"), QStringLiteral("x"));
        QString error;
        QVERIFY(!store.save(document, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!store.remove(QStringLiteral("../x"), &error));
    }

    void switchingDataPathMovesSubsequentReadsAndWrites()
    {
        QTemporaryDir first;
        QTemporaryDir second;
        QVERIFY(first.isValid());
        QVERIFY(second.isValid());
        BoardStore store(first.path());

        BoardDocument document;
        document.goalId = QStringLiteral("goal-switch");
        QVERIFY(store.save(document));
        QVERIFY(store.load(QStringLiteral("goal-switch")).found);
        QVERIFY(store.filePath(QStringLiteral("goal-switch"))
                    .startsWith(first.path()));

        store.setDataPath(second.path());
        QCOMPARE(store.dataPath(), second.path());
        QVERIFY(store.filePath(QStringLiteral("goal-switch"))
                    .startsWith(second.path()));
        // 旧目录的板不复制：新目录第一次读是“没有板”，不是旧内容。
        QVERIFY(!store.load(QStringLiteral("goal-switch")).found);
        QVERIFY(store.save(document));
        QVERIFY(store.load(QStringLiteral("goal-switch")).found);
        // 旧目录那份还在（只是板窗不再读它）。
        BoardStore oldStore(first.path());
        QVERIFY(oldStore.load(QStringLiteral("goal-switch")).found);
    }

    /// 换目录的“先验证、后提交”（ADR-0165）：旧板存不回去就不切，重试同一目标才成功；
    /// 守卫存过之后重绑不再保存第二次。
    void dataPathSwitchBindingRefusesWhenOldBoardCannotBeSaved()
    {
        QTemporaryDir first;
        QTemporaryDir second;
        QVERIFY(first.isValid());
        QVERIFY(second.isValid());
        BoardStore oldStore(first.path());
        BoardDocument document =
            sampleDocument(QStringLiteral("goal-switch"), QStringLiteral("旧内容"));
        QString error;
        QVERIFY2(oldStore.save(document, &error), qPrintable(error));
        const QString oldPath = oldStore.filePath(QStringLiteral("goal-switch"));
        const QByteArray oldBytes = readAll(oldPath);

        board_data_path::Binding binding(first.path());
        int saveCalls = 0;
        bool canSave = false;
        const auto saveNow = [&saveCalls, &canSave, &oldStore, &document, &error]() {
            ++saveCalls;
            return canSave && oldStore.save(document, &error);
        };

        // 存不进去：验证失败，绑定、文档与旧板字节都不动。
        QVERIFY(!binding.prepareLeaving(true, false, saveNow));
        QCOMPARE(saveCalls, 1);
        QCOMPARE(binding.path(), first.path());
        QVERIFY(!binding.oldBoardSaved());
        QCOMPARE(document.cards.at(0).text, QStringLiteral("旧内容"));
        QCOMPARE(readAll(oldPath), oldBytes);

        // 释放占用后重试**同一目标**：保存一次，然后提交绑定。
        canSave = true;
        QVERIFY(binding.prepareLeaving(true, false, saveNow));
        QCOMPARE(saveCalls, 2);
        QVERIFY(binding.oldBoardSaved());
        QVERIFY(binding.commit(second.path()));
        QCOMPARE(binding.path(), second.path());
        QCOMPARE(saveCalls, 2); // commit 不再保存第二次
        QCOMPARE(readAll(oldPath), oldBytes); // 旧目录那份仍在（不复制）
    }

    void corruptFileIsAnErrorNotAnEmptyBoard()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        QVERIFY(QDir().mkpath(store.directory()));
        QVERIFY(writeText(store.filePath(QStringLiteral("goal-1")), QByteArray("{")));
        const BoardLoadResult result = store.load(QStringLiteral("goal-1"));
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
    }

    void futureVersionIsAnError()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        QVERIFY(QDir().mkpath(store.directory()));
        QJsonObject object;
        object.insert(QStringLiteral("Version"), 2);
        object.insert(QStringLiteral("GoalId"), QStringLiteral("goal-1"));
        QVERIFY(writeText(store.filePath(QStringLiteral("goal-1")),
                          QJsonDocument(object).toJson()));
        const BoardLoadResult result = store.load(QStringLiteral("goal-1"));
        QVERIFY(!result.ok);
        QVERIFY(!result.error.isEmpty());
    }

    void goalIdMismatchIsAnError()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BoardStore store(dir.path());
        QVERIFY(QDir().mkpath(store.directory()));
        QJsonObject object;
        object.insert(QStringLiteral("Version"), 1);
        object.insert(QStringLiteral("GoalId"), QStringLiteral("other-goal"));
        QVERIFY(writeText(store.filePath(QStringLiteral("goal-1")),
                          QJsonDocument(object).toJson()));
        const BoardLoadResult result = store.load(QStringLiteral("goal-1"));
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains(QStringLiteral("GoalId")));
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardStoreTest)

#include "BoardStoreTest.moc"
