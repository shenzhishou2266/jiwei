// 闹钟读门面（02）：真实 Rust FFI + 临时文件。
//
// 钉住四件事：
//   1. 页 / 闹钟 / 选中页 / LastFired 的值快照与排序（HH:mm、文本、id；非法时间在最后）；
//   2. 坏文件给空白「日常」+ loadError，原文件逐字节不动；
//   3. 选中页非法只在内存里回落第一页，读路径不写盘；
//   4. changed() 只对 alarmsPath 发；reload() 与 auto-write 的 rebase 接缝可用。
#include "appcontext.h"
#include "data/AlarmRepository.h"
#include "data/DataChange.h"

#include <QFile>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

using namespace jiwei;

namespace
{
bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray sampleDocument()
{
    return QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "page-work",
  "Pages": [
    { "Id": "page-daily", "Name": "日常", "Enabled": true, "Alarms": [] },
    { "Id": "page-work", "Name": "临时", "Enabled": false, "Alarms": [
      { "Id": "a-late", "Time": "09:15", "Label": "开会", "Sound": "音效二", "Enabled": true },
      { "Id": "a-early", "Time": "07:00", "Label": "起床", "Sound": "音效一", "Enabled": false },
      { "Id": "a-bad", "Time": "7:00", "Label": "坏时间", "Sound": "不存在", "Enabled": true }
    ] }
  ],
  "LastFired": { "a-early": { "Date": "2026-11-01", "Time": "07:00" } }
})");
}
} // namespace

class AlarmRepositoryTest : public QObject
{
    Q_OBJECT

private slots:
    void snapshotReadsPagesSelectedAndSortedAlarms()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));
        const QByteArray original = readFile(path);

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);

        const AlarmsSnapshot snapshot = repository.snapshot();
        QCOMPARE(snapshot.loadError, QString());
        QCOMPARE(snapshot.selectedPageId, QStringLiteral("page-work"));
        QCOMPARE(snapshot.pages.size(), 2);
        QCOMPARE(snapshot.pages[0].name, QStringLiteral("日常"));
        QCOMPARE(snapshot.pages[1].name, QStringLiteral("临时"));
        QVERIFY(!snapshot.pages[1].enabled);
        QCOMPARE(snapshot.pages[1].alarms.size(), 3);

        const Alarm &early = snapshot.pages[1].alarms[0];
        QCOMPARE(early.id, QStringLiteral("a-early"));
        QCOMPARE(early.time, QStringLiteral("07:00"));
        QVERIFY(early.timeValid);
        QCOMPARE(early.lastFired.date, QStringLiteral("2026-11-01"));
        QCOMPARE(early.lastFired.time, QStringLiteral("07:00"));
        QCOMPARE(snapshot.pages[1].alarms[1].id, QStringLiteral("a-late"));
        const Alarm &bad = snapshot.pages[1].alarms[2];
        QCOMPARE(bad.id, QStringLiteral("a-bad"));
        QCOMPARE(bad.time, QStringLiteral("7:00")); // 原串保留
        QVERIFY(!bad.timeValid);
        QCOMPARE(bad.sound, QStringLiteral("音效一")); // 未知值只在内存里回落

        QCOMPARE(readFile(path), original); // 读路径不写盘
        QCOMPARE(repository.selectedPageId(), QStringLiteral("page-work"));
        QCOMPARE(repository.loadError(), QString());
    }

    void invalidSelectedPageFallsBackToFirstPageWithoutWriting()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        const QByteArray document = QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "gone",
  "Pages": [ { "Id": "p1", "Name": "日常", "Enabled": true, "Alarms": [] } ],
  "LastFired": {}
})");
        QVERIFY(writeFile(path, document));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        const AlarmsSnapshot snapshot = repository.snapshot();
        QCOMPARE(snapshot.selectedPageId, QStringLiteral("p1"));
        QCOMPARE(readFile(path), document);
    }

    void badFileGivesEmptyDailyPageAndKeepsBytes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        const QByteArray broken = QByteArrayLiteral("{ \"Version\": 1, \"Pages\": [");
        QVERIFY(writeFile(path, broken));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        const AlarmsSnapshot snapshot = repository.snapshot();
        QVERIFY(!snapshot.loadError.isEmpty());
        QCOMPARE(snapshot.pages.size(), 1);
        QCOMPARE(snapshot.pages[0].name, QStringLiteral("日常"));
        QVERIFY(snapshot.pages[0].enabled);
        QVERIFY(snapshot.pages[0].alarms.isEmpty());
        QCOMPARE(snapshot.selectedPageId, snapshot.pages[0].id);
        QVERIFY(snapshot.allPagesEmpty());
        QCOMPARE(readFile(path), broken);
    }

    void changedOnlyReactsToAlarmsPath()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goals = dir.filePath(QStringLiteral("goals.json"));
        const QString sessions = dir.filePath(QStringLiteral("sessions.json"));
        const QString settings = dir.filePath(QStringLiteral("settings.json"));
        const QString alarms = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(goals, QByteArrayLiteral("[]")));
        QVERIFY(writeFile(sessions, QByteArrayLiteral("[]")));
        QVERIFY(writeFile(settings, QByteArrayLiteral("{}")));
        QVERIFY(writeFile(alarms, sampleDocument()));

        AppContext context;
        context.goalsPath = goals;
        context.sessionsPath = sessions;
        context.alarmsPath = alarms;
        context.watcher = new Watcher;
        context.watcher->setPaths(DataPaths{goals, sessions, settings, alarms});
        AlarmRepository repository(&context);
        QCOMPARE(repository.snapshot().pages.size(), 2); // 惰性绑定监视器

        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&repository, &AlarmRepository::changed);

        QVERIFY(writeFile(goals, QByteArrayLiteral("[{\"Id\":\"g\"}]")));
        QVERIFY(context.watcher->changed());
        QCOMPARE(spy.count(), 0); // goals.json 与闹钟无关

        QVERIFY(writeFile(sessions, QByteArrayLiteral("[{\"Id\":\"s\"}]")));
        QVERIFY(context.watcher->changed());
        QCOMPARE(spy.count(), 0); // sessions.json 与闹钟无关

        QVERIFY(writeFile(settings, QByteArrayLiteral("{\"Theme\":\"Dark\"}")));
        QVERIFY(context.watcher->changed());
        QCOMPARE(spy.count(), 0); // settings.json 与闹钟无关

        QVERIFY(writeFile(alarms, sampleDocument() + QByteArrayLiteral("\n")));
        QVERIFY(context.watcher->changed());
        QCOMPARE(spy.count(), 1);
    }

    void reloadAndOwnWriteRebaseReachTheNewPath()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString first = dir.filePath(QStringLiteral("first.json"));
        const QString second = dir.filePath(QStringLiteral("second.json"));
        QVERIFY(writeFile(first, sampleDocument()));
        QVERIFY(writeFile(second, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "only",
  "Pages": [ { "Id": "only", "Name": "休闲", "Enabled": true, "Alarms": [] } ]
})")));

        AppContext context;
        context.alarmsPath = first;
        context.watcher = new Watcher;
        context.watcher->setPaths(DataPaths{QString(), QString(), QString(), first});
        AlarmRepository repository(&context);
        QCOMPARE(repository.snapshot().pages.first().name, QStringLiteral("日常"));

        QSignalSpy spy(&repository, &AlarmRepository::changed);
        repository.reload();
        QCOMPARE(spy.count(), 1);

        // 换数据目录：路径在调用时解析，不缓存旧路径。
        context.alarmsPath = second;
        repository.reload();
        QCOMPARE(repository.snapshot().pages.first().name, QStringLiteral("休闲"));

        // 本进程写完自己那份：对齐监视器基线，下一次 changed() 不把自己的写当外部改动。
        context.watcher->setPaths(DataPaths{QString(), QString(), QString(), second});
        QVERIFY(writeFile(second, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "only",
  "Pages": [ { "Id": "only", "Name": "临时", "Enabled": true, "Alarms": [] } ]
})")));
        repository.rebaseOwnWrite();
        QCOMPARE(context.watcher->lastRebaseStamps(), 1);
        QVERIFY(!context.watcher->changed());
        QCOMPARE(repository.snapshot().pages.first().name, QStringLiteral("临时"));
    }

    void applyDataPathReloadsSelectedPageAndLastFiredFromTheNewDirectory()
    {
        QTemporaryDir firstDir;
        QTemporaryDir secondDir;
        QVERIFY(firstDir.isValid());
        QVERIFY(secondDir.isValid());
        QVERIFY(writeFile(firstDir.filePath(QStringLiteral("alarms.json")), QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "old-page",
  "Pages": [ { "Id": "old-page", "Name": "旧目录", "Enabled": true, "Alarms": [
    { "Id": "old-alarm", "Time": "07:00", "Label": "旧", "Sound": "音效一", "Enabled": true }
  ] } ],
  "LastFired": { "old-alarm": { "Date": "2026-11-01", "Time": "07:00" } }
})")));
        QVERIFY(writeFile(secondDir.filePath(QStringLiteral("alarms.json")), QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "new-page",
  "Pages": [ { "Id": "new-page", "Name": "新目录", "Enabled": true, "Alarms": [
    { "Id": "new-alarm", "Time": "08:00", "Label": "新", "Sound": "音效二", "Enabled": true }
  ] } ],
  "LastFired": { "new-alarm": { "Date": "2026-11-02", "Time": "08:00" } }
})")));

        AppContext context;
        context.watcher = new Watcher;
        context.setDataPath(firstDir.path());
        AlarmRepository repository(&context);

        const AlarmsSnapshot before = repository.snapshot();
        QCOMPARE(before.selectedPageId, QStringLiteral("old-page"));
        QCOMPARE(before.pages.first().alarms.first().lastFired.date,
                 QStringLiteral("2026-11-01"));

        int switches = 0;
        context.beforeDataPathSwitch = [&switches]() { ++switches; };

        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&repository, &AlarmRepository::changed);
        // 只验“闹钟换目录会重读”：探针 / 测试不写真实 settings.json（ADR-0165 的 ContextOnly）。
        context.applyDataPath(secondDir.path(), AppContext::DataPathPersistence::ContextOnly);

        QCOMPARE(switches, 1); // 换目录前先停响铃
        QCOMPARE(context.alarmsPath,
                 secondDir.filePath(QStringLiteral("alarms.json")));
        QVERIFY(spy.count() >= 1); // reload 与 notifyStale 都会让仓库重取
        const AlarmsSnapshot after = repository.snapshot();
        QCOMPARE(after.selectedPageId, QStringLiteral("new-page"));
        QCOMPARE(after.pages.first().name, QStringLiteral("新目录"));
        QCOMPARE(after.pages.first().alarms.first().lastFired.date,
                 QStringLiteral("2026-11-02"));
        QCOMPARE(after.pages.first().alarms.first().lastFired.time,
                 QStringLiteral("08:00"));
    }

    void writeTransactionsRereadLatestAndKeepExternalEdits()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        QCOMPARE(repository.snapshot().pages.size(), 2);

        // 另一个实例 / 手改：改名 page-daily、加一页，并改 a-late 的文本。
        QVERIFY(writeFile(path, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "page-work",
  "Pages": [
    { "Id": "page-daily", "Name": "外部改名", "Enabled": true, "Alarms": [] },
    { "Id": "page-work", "Name": "临时", "Enabled": false, "Alarms": [
      { "Id": "a-late", "Time": "09:15", "Label": "外部文本", "Sound": "音效二", "Enabled": true }
    ] },
    { "Id": "external-page", "Name": "外部新增", "Enabled": true, "Alarms": [] }
  ],
  "LastFired": {}
})")));

        // 本进程这一笔写事务必须基于磁盘最新（不是内存里的旧快照）。
        QVERIFY(repository.setAlarmEnabled(QStringLiteral("a-late"), false).success);

        const AlarmsSnapshot snapshot = repository.snapshot();
        QCOMPARE(snapshot.pages.size(), 3);
        QCOMPARE(snapshot.page(QStringLiteral("page-daily"))->name, QStringLiteral("外部改名"));
        QVERIFY(snapshot.page(QStringLiteral("external-page")) != nullptr);
        const Alarm &edited = snapshot.page(QStringLiteral("page-work"))->alarms.first();
        QCOMPARE(edited.label, QStringLiteral("外部文本")); // 外改没被旧快照覆盖
        QVERIFY(!edited.enabled); // 本进程只改自己这一笔
    }

    void mutationsRoundTripAndNewPageIsSelected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);

        const AlarmMutationResult added = repository.addPage(QStringLiteral("休闲"));
        QVERIFY2(added.success, qPrintable(added.error));
        QVERIFY(!added.id.isEmpty());
        AlarmsSnapshot snapshot = repository.snapshot();
        QCOMPARE(snapshot.pages.size(), 3);
        QCOMPARE(snapshot.selectedPageId, added.id.trimmed()); // 新页保存后立即选中

        QVERIFY(repository.renamePage(added.id, QStringLiteral("工作")).success);
        QVERIFY(repository.setPageEnabled(added.id, false).success);
        snapshot = repository.snapshot();
        const AlarmPage *page = snapshot.page(added.id);
        QVERIFY(page != nullptr);
        QCOMPARE(page->name, QStringLiteral("工作"));
        QVERIFY(!page->enabled);

        const AlarmMutationResult alarm =
            repository.addAlarm(added.id, QStringLiteral("08:30"), QStringLiteral("开会"),
                                QStringLiteral("音效二"), false);
        QVERIFY2(alarm.success, qPrintable(alarm.error));
        QVERIFY(!alarm.id.isEmpty());
        QCOMPARE(repository.snapshot().page(added.id)->alarms.size(), 1);
        QVERIFY2(!repository.snapshot().page(added.id)->alarms.first().enabled,
                 "新增对话框的启用开关要落盘");

        QVERIFY(repository
                    .updateAlarm(alarm.id, QStringLiteral("07:05"), QStringLiteral("起床"),
                                 QStringLiteral("音效三"), true)
                    .success);
        QVERIFY2(repository.snapshot().page(added.id)->alarms.first().enabled,
                 "编辑对话框的启用开关要落盘");
        QVERIFY(repository.setAlarmEnabled(alarm.id, false).success);
        snapshot = repository.snapshot();
        const Alarm &edited = snapshot.page(added.id)->alarms.first();
        QCOMPARE(edited.time, QStringLiteral("07:05"));
        QCOMPARE(edited.label, QStringLiteral("起床"));
        QCOMPARE(edited.sound, QStringLiteral("音效三"));
        QVERIFY(!edited.enabled);

        QVERIFY(repository.deleteAlarm(alarm.id).success);
        QVERIFY(repository.snapshot().page(added.id)->alarms.isEmpty());
        QVERIFY(repository.deletePage(added.id).success);
        QCOMPARE(repository.snapshot().pages.size(), 2);
    }

    void mutationsResortAlarmsByTimeThenLabel()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        QVERIFY(repository.addAlarm(QStringLiteral("page-daily"), QStringLiteral("09:00"),
                                    QStringLiteral("乙"), QStringLiteral("音效一")).success);
        QVERIFY(repository.addAlarm(QStringLiteral("page-daily"), QStringLiteral("07:00"),
                                    QStringLiteral("甲"), QStringLiteral("音效一")).success);
        const AlarmMutationResult noon = repository.addAlarm(
            QStringLiteral("page-daily"), QStringLiteral("12:00"), QStringLiteral("丙"),
            QStringLiteral("音效一"));
        QVERIFY(noon.success);

        const auto times = [&repository]() {
            QStringList result;
            const AlarmsSnapshot snapshot = repository.snapshot();
            const AlarmPage *page = snapshot.page(QStringLiteral("page-daily"));
            for (const Alarm &alarm : page->alarms) {
                result << alarm.time;
            }
            return result;
        };
        QCOMPARE(times(), QStringList({QStringLiteral("07:00"), QStringLiteral("09:00"),
                                       QStringLiteral("12:00")}));

        // 改时间后当场重排（不是等下次重启）。
        QVERIFY(repository.updateAlarm(noon.id, QStringLiteral("06:30"),
                                       QStringLiteral("丙"), QStringLiteral("音效一"))
                    .success);
        QCOMPARE(times(), QStringList({QStringLiteral("06:30"), QStringLiteral("07:00"),
                                       QStringLiteral("09:00")}));
    }

    void deleteSelectedPageSelectsAdjacentThenRejectsLastPage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "p2",
  "Pages": [
    { "Id": "p1", "Name": "日常", "Enabled": true, "Alarms": [] },
    { "Id": "p2", "Name": "休闲", "Enabled": true, "Alarms": [] },
    { "Id": "p3", "Name": "临时", "Enabled": true, "Alarms": [] }
  ]
})")));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        QCOMPARE(repository.selectedPageId(), QStringLiteral("p2"));

        QVERIFY(repository.deletePage(QStringLiteral("p2")).success);
        QCOMPARE(repository.selectedPageId(), QStringLiteral("p3"));

        QVERIFY(repository.deletePage(QStringLiteral("p3")).success);
        QCOMPARE(repository.selectedPageId(), QStringLiteral("p1"));

        const AlarmMutationResult rejected = repository.deletePage(QStringLiteral("p1"));
        QVERIFY(!rejected.success);
        QVERIFY(!rejected.error.isEmpty());
        QVERIFY(rejected.kind == AlarmErrorKind::Validation);
        QCOMPARE(repository.snapshot().pages.size(), 1);
    }

    void mutationFailuresSurfaceCoreTextAndDoNotWrite()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));
        const QByteArray before = readFile(path);

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        const AlarmMutationResult bad =
            repository.addAlarm(QStringLiteral("page-daily"), QStringLiteral("7:00"),
                                QString(), QStringLiteral("音效一"));
        QVERIFY(!bad.success);
        QVERIFY2(!bad.error.isEmpty(), "失败必须把核心原文交回调用方");
        QVERIFY(bad.kind == AlarmErrorKind::Validation);
        QCOMPARE(readFile(path), before);
    }

    void validationErrorsArriveAsCoreTextWithoutWriting()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));
        const QByteArray before = readFile(path);

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);

        const AlarmMutationResult emptyName = repository.addPage(QStringLiteral("   "));
        QVERIFY(!emptyName.success);
        QCOMPARE(emptyName.error, QStringLiteral("页名不能为空"));
        QVERIFY(emptyName.kind == AlarmErrorKind::Validation);

        const AlarmMutationResult duplicate = repository.addPage(QStringLiteral("日常"));
        QVERIFY(!duplicate.success);
        QCOMPARE(duplicate.error, QStringLiteral("已经有同名页「日常」"));
        QVERIFY(duplicate.kind == AlarmErrorKind::Validation);

        const AlarmMutationResult tooLong =
            repository.addPage(QStringLiteral("字").repeated(17));
        QVERIFY(!tooLong.success);
        QCOMPARE(tooLong.error, QStringLiteral("页名最多 16 个字"));
        QVERIFY(tooLong.kind == AlarmErrorKind::Validation);

        const AlarmMutationResult longLabel = repository.addAlarm(
            QStringLiteral("page-daily"), QStringLiteral("07:00"),
            QStringLiteral("文").repeated(25), QStringLiteral("音效一"));
        QVERIFY(!longLabel.success);
        QCOMPARE(longLabel.error, QStringLiteral("文本最多 24 个字"));
        QVERIFY(longLabel.kind == AlarmErrorKind::Validation);

        QCOMPARE(readFile(path), before);
    }

    void firstSaveAfterBadFileBacksUpOriginalAndOverwritesOldBackup()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        const QString backup = dir.filePath(QStringLiteral("alarms.json.bak"));
        const QByteArray broken = QByteArrayLiteral("{ \"Version\": 1, \"Pages\": [");
        QVERIFY(writeFile(path, broken));
        QVERIFY(writeFile(backup, QByteArrayLiteral("旧备份")));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);
        QVERIFY(!repository.snapshot().loadError.isEmpty());
        QCOMPARE(readFile(path), broken); // 读失败时原文件一字节不动

        const AlarmMutationResult saved = repository.addPage(QStringLiteral("新页 1"));
        QVERIFY2(saved.success, qPrintable(saved.error));
        QCOMPARE(readFile(backup), broken); // 第一次保存前覆盖为原文件逐字节副本
        QVERIFY(repository.snapshot().loadError.isEmpty());

        QVERIFY(repository.addPage(QStringLiteral("新页 2")).success);
        QCOMPARE(readFile(backup), broken); // 之后的保存不再改写备份
    }

    void failedSwitchReturnsCoreErrorAndSnapshotKeepsTheStoredState()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));
        const QByteArray before = readFile(path);

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);

        const AlarmsSnapshot initial = repository.snapshot();
        const AlarmPage *work = initial.page(QStringLiteral("page-work"));
        QVERIFY(work != nullptr);
        bool initiallyEnabled = false;
        for (const Alarm &alarm : work->alarms) {
            if (alarm.id == QStringLiteral("a-late")) {
                initiallyEnabled = alarm.timeValid && alarm.enabled;
            }
        }
        QVERIFY(initiallyEnabled);

        QVERIFY(QFile::setPermissions(
            path, QFileDevice::ReadOwner | QFileDevice::ReadUser | QFileDevice::ReadGroup
                      | QFileDevice::ReadOther));
        const AlarmMutationResult switched =
            repository.setAlarmEnabled(QStringLiteral("a-late"), false);
        QVERIFY2(!switched.success, "只读文件上的开关写必须失败");
        QVERIFY2(!switched.error.isEmpty(), "失败必须带核心原因");
        QVERIFY(switched.kind == AlarmErrorKind::SaveFailed);
        QCOMPARE(readFile(path), before); // 写失败不改文件

        const AlarmsSnapshot after = repository.snapshot();
        const AlarmPage *afterPage = after.page(QStringLiteral("page-work"));
        QVERIFY(afterPage != nullptr);
        bool stillEnabled = false;
        for (const Alarm &alarm : afterPage->alarms) {
            if (alarm.id == QStringLiteral("a-late")) {
                stillEnabled = alarm.enabled;
            }
        }
        QVERIFY2(stillEnabled, "界面按最新快照重画时开关回到真实状态");

        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                                | QFileDevice::ReadUser | QFileDevice::WriteUser
                                                | QFileDevice::ReadGroup
                                                | QFileDevice::ReadOther));
    }

    void markFiredWritesEachOwnDueMarkInOneTransaction()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));

        AppContext context;
        context.alarmsPath = path;
        AlarmRepository repository(&context);

        QVector<AlarmFiredMark> marks;
        marks.append({QStringLiteral("a-early"), QStringLiteral("2026-11-01"),
                      QStringLiteral("06:59")});
        marks.append({QStringLiteral("a-late"), QStringLiteral("2026-11-02"),
                      QStringLiteral("09:15")});
        const AlarmMutationResult result = repository.markFired(marks);
        QVERIFY2(result.success, qPrintable(result.error));

        const AlarmsSnapshot snapshot = repository.snapshot();
        const AlarmPage *page = snapshot.page(QStringLiteral("page-work"));
        QVERIFY(page != nullptr);
        QString earlyDate;
        QString earlyTime;
        QString lateDate;
        QString lateTime;
        for (const Alarm &alarm : page->alarms) {
            if (alarm.id == QStringLiteral("a-early")) {
                earlyDate = alarm.lastFired.date;
                earlyTime = alarm.lastFired.time;
            } else if (alarm.id == QStringLiteral("a-late")) {
                lateDate = alarm.lastFired.date;
                lateTime = alarm.lastFired.time;
            }
        }
        QCOMPARE(earlyDate, QStringLiteral("2026-11-01"));
        QCOMPARE(earlyTime, QStringLiteral("06:59"));
        QCOMPARE(lateDate, QStringLiteral("2026-11-02"));
        QCOMPARE(lateTime, QStringLiteral("09:15"));

        // 不存在的 id 整组拒绝：文件里已有的标记原样保留。
        const QByteArray before = readFile(path);
        const AlarmMutationResult rejected =
            repository.markFired({AlarmFiredMark{QStringLiteral("gone"),
                                                 QStringLiteral("2026-11-03"),
                                                 QStringLiteral("07:00")}});
        QVERIFY(!rejected.success);
        QVERIFY(!rejected.error.isEmpty());
        QVERIFY(rejected.kind == AlarmErrorKind::NotFound);
        QCOMPARE(readFile(path), before);
    }

    void ownMutationsRebaseTheWatcherWhileExternalChangesReload()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("alarms.json"));
        QVERIFY(writeFile(path, sampleDocument()));

        AppContext context;
        context.alarmsPath = path;
        context.watcher = new Watcher;
        context.watcher->setPaths(DataPaths{QString(), QString(), QString(), path});
        AlarmRepository repository(&context);

        const AlarmMutationResult added = repository.addPage(QStringLiteral("休闲"));
        QVERIFY(added.success);
        QVERIFY(!context.watcher->changed()); // 自己的写已经 rebase

        qRegisterMetaType<QVector<QString>>("QVector<QString>");
        QSignalSpy spy(&repository, &AlarmRepository::changed);
        QVERIFY(writeFile(path, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "external",
  "Pages": [
    { "Id": "only", "Name": "外部", "Enabled": true, "Alarms": [] },
    { "Id": "external", "Name": "外部选中", "Enabled": true, "Alarms": [
      { "Id": "a-ext", "Time": "08:00", "Label": "外部闹钟", "Sound": "音效二", "Enabled": true }
    ] }
  ],
  "LastFired": { "a-ext": { "Date": "2026-11-04", "Time": "08:00" } }
})")));
        QVERIFY(context.watcher->changed());
        QCOMPARE(spy.count(), 1);
        const AlarmsSnapshot external = repository.snapshot();
        QCOMPARE(external.pages.first().name, QStringLiteral("外部"));
        QCOMPARE(external.selectedPageId, QStringLiteral("external"));
        QCOMPARE(external.selectedPage()->alarms.first().lastFired.date,
                 QStringLiteral("2026-11-04"));
    }
};

QTEST_MAIN(AlarmRepositoryTest)
#include "AlarmRepositoryTest.moc"
