#include "probes/AlarmProbes.h"

#include "probes/RunContext.h"

#include "MainWindow.h"
#include "alarms/AlarmRingController.h"
#include "alarms/AlarmScheduler.h"
#include "appcontext.h"
#include "audio/AudioService.h"
#include "controls/ConfirmDialog.h"
#include "controls/HomeModeControl.h"
#include "controls/SaveFailureText.h"
#include "controls/TimeWheelPicker.h"
#include "core/CoreError.h"
#include "core/Guard.h"
#include "data/AlarmRepository.h"
#include "data/Alarms.h"
#include "data/DataChange.h"
#include "data/Settings.h"
#include "pages/AlarmDialogs.h"
#include "pages/AlarmPage.h"
#include "pages/HomePage.h"
#include "pages/PomodoroPage.h"
#include "probes/ProbeArgs.h"
#include "probes/ProbeReport.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QMouseEvent>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolTip>
#include <QVector>

#include <cstdio>

#include <jiwei_ffi.h>

namespace jiwei
{
namespace probes
{
namespace
{

/// 闹钟探针的假快照 / 假时钟：不碰 alarms.json，输出只用于核对判定与两只表。
Alarm tickAlarm(const QString &id, const QString &time, bool enabled = true,
                bool timeValid = true)
{
    Alarm value;
    value.id = id;
    value.pageId = QStringLiteral("page-1");
    value.time = time;
    value.timeValid = timeValid;
    value.enabled = enabled;
    value.sound = QStringLiteral("音效一");
    return value;
}

AlarmsSnapshot tickSnapshot(const QString &selectedPageId, bool pageEnabled,
                            const QVector<Alarm> &alarms)
{
    AlarmPage page;
    page.id = QStringLiteral("page-1");
    page.name = QStringLiteral("日常");
    page.enabled = pageEnabled;
    page.alarms = alarms;

    AlarmsSnapshot snapshot;
    snapshot.selectedPageId = selectedPageId;
    snapshot.pages.append(page);
    return snapshot;
}

QStringList activeAlarmIds(const AlarmsSnapshot &snapshot)
{
    QStringList ids;
    const AlarmPage *page = snapshot.selectedPage();
    if (page == nullptr || !page->enabled) {
        return ids;
    }
    for (const Alarm &alarm : page->alarms) {
        if (alarm.enabled && alarm.timeValid
            && QTime::fromString(alarm.time, QStringLiteral("HH:mm")).isValid()) {
            ids << alarm.id;
        }
    }
    return ids;
}

QString lastFiredText(const QHash<QString, FiredMark> &lastFired)
{
    QStringList parts;
    for (auto it = lastFired.constBegin(); it != lastFired.constEnd(); ++it) {
        parts << QStringLiteral("%1=%2 %3").arg(it.key(), it.value().date, it.value().time);
    }
    parts.sort();
    return parts.isEmpty() ? QStringLiteral("none") : parts.join(QLatin1Char(','));
}

void appendTickLine(QStringList &lines, const QString &name, const AlarmScheduler &scheduler,
                    const AlarmsSnapshot &snapshot,
                    const QHash<QString, FiredMark> &lastFired)
{
    const QDateTime now = scheduler.lastNow();
    const QVector<AlarmOccurrence> due =
        dueAlarms(now, snapshot, lastFired, scheduler.lastCatchUpFrom());
    QStringList dueIds;
    for (const AlarmOccurrence &occurrence : due) {
        dueIds << QStringLiteral("%1@%2 %3")
                      .arg(occurrence.alarmId,
                           occurrence.dueDate.toString(QStringLiteral("yyyy-MM-dd")),
                           occurrence.dueTime.toString(QStringLiteral("HH:mm")));
    }

    QStringList skipped = activeAlarmIds(snapshot);
    for (const AlarmOccurrence &occurrence : due) {
        skipped.removeAll(occurrence.alarmId);
    }

    lines << QStringLiteral(
                 "case=%1 now=%2 selected=%3 catchUpFrom=%4 dueIds=%5 skipped=%6 "
                 "lastFired=%7 clockMode=%8")
                 .arg(name, now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                      snapshot.selectedPageId,
                      scheduler.lastCatchUpFrom().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                      dueIds.isEmpty() ? QStringLiteral("none") : dueIds.join(QLatin1Char(',')),
                      skipped.isEmpty() ? QStringLiteral("none") : skipped.join(QLatin1Char(',')),
                      lastFiredText(lastFired), scheduler.lastClockMode());
}

/// 文件 SHA-256（不存在 → `<missing>`）。`--probe-alarms` 用它证明读路径没改盘。
QString sha256File(const QString &path)
{
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return QStringLiteral("<missing>");
    }
    return QString::fromLatin1(
        QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex());
}

} // namespace

int runAlarmProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const AppContext *context = ctx.context;
    const QStringList &args = ctx.args;
    const ProbeArgs &probeArgs = ctx.probeArgs;


    // --probe-alarms [报告]：只读打印 snapshot_json / selected_page / load_error，
    // 并用前后 SHA-256 证明读路径没有改写 alarms.json。
    const int alarmsProbeArg = int(probeArgs.indexOf(QStringLiteral("--probe-alarms")));
    if (alarmsProbeArg >= 0) {
        QStringList lines;
        const QString path = context != nullptr ? context->alarmsPath : QString();
        lines << QStringLiteral("alarms_path=%1").arg(path);
        const QString before = sha256File(path);

        const QByteArray pathBytes = path.toUtf8();
        HandleGuard<jiwei_alarms_free> alarms(jiwei_alarms_load(pathBytes.constData()));
        if (alarms.isNull()) {
            lines << QStringLiteral("load_error=%1").arg(coreerror::last());
        } else {
            FfiString snapshot(jiwei_alarms_snapshot_json(alarms.get()));
            FfiString selected(jiwei_alarms_selected_page(alarms.get()));
            FfiString loadError(jiwei_alarms_load_error(alarms.get()));
            lines << QStringLiteral("snapshot_json_begin");
            lines << snapshot.value();
            lines << QStringLiteral("snapshot_json_end");
            lines << QStringLiteral("selected_page=%1").arg(selected.value());
            lines << QStringLiteral("load_error=%1").arg(loadError.value());
        }

        const QString after = sha256File(path);
        lines << QStringLiteral("sha256_before=%1").arg(before);
        lines << QStringLiteral("sha256_after=%1").arg(after);
        lines << QStringLiteral("file_unchanged=%1").arg(before == after ? 1 : 0);

        if (alarmsProbeArg + 1 < args.size() && !args.at(alarmsProbeArg + 1).startsWith('-')) {
            writeProbeReport(args.at(alarmsProbeArg + 1), lines);
        }
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-data-path <报告> <第二个数据目录>：外部改 alarms.json → 等监视器重载
    // → `AppContext::applyDataPath()` 换目录，再读一遍；证明 alarmsPath、选中页与 LastFired
    // 都跟着新目录走，且仓库只对 alarms.json 的变化发 changed()。
    const int alarmDataPathArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-alarm-data-path")));
    if (alarmDataPathArg >= 0 && alarmDataPathArg + 2 < args.size()) {
        const QString report = args.at(alarmDataPathArg + 1);
        const QString target = args.at(alarmDataPathArg + 2);
        QStringList lines;
        if (context == nullptr || context->alarms == nullptr) {
            lines << QStringLiteral("alarm_repository=missing");
        } else {
            const auto describe = [&lines](const QString &name,
                                           const AlarmsSnapshot &snapshot,
                                           const QString &path) {
                QStringList pages;
                for (const AlarmPage &page : snapshot.pages) {
                    pages << QStringLiteral("%1:%2:%3")
                                 .arg(page.id, page.name, page.enabled ? QStringLiteral("on")
                                                                       : QStringLiteral("off"));
                }
                QStringList fired;
                if (const AlarmPage *selected = snapshot.selectedPage()) {
                    for (const Alarm &alarm : selected->alarms) {
                        fired << QStringLiteral("%1@%2T%3")
                                     .arg(alarm.id, alarm.lastFired.date, alarm.lastFired.time);
                    }
                }
                lines << QStringLiteral("case=%1 path=%2 selected=%3 pages=%4 lastFired=%5")
                             .arg(name, path, snapshot.selectedPageId,
                                  pages.isEmpty() ? QStringLiteral("none")
                                                  : pages.join(QLatin1Char('|')),
                                  fired.isEmpty() ? QStringLiteral("none")
                                                  : fired.join(QLatin1Char('|')));
            };

            int changedCount = 0;
            QObject::connect(context->alarms, &AlarmRepository::changed, &window,
                             [&changedCount]() { ++changedCount; });

            describe(QStringLiteral("initial"), context->alarms->snapshot(),
                     context->alarmsPath);
            // 真的由外部改写 alarms.json（另一实例 / 手改）：等监视器重载后再读。
            {
                const QByteArray external = QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "ext-page",
  "Pages": [ { "Id": "ext-page", "Name": "外部页", "Enabled": true, "Alarms": [
    { "Id": "ext-alarm", "Time": "07:00", "Label": "外部", "Sound": "音效一", "Enabled": true }
  ] } ],
  "LastFired": { "ext-alarm": { "Date": "2026-11-02", "Time": "07:00" } }
})");
                QFile externalFile(context->alarmsPath);
                if (externalFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    externalFile.write(external);
                }
            }
            QEventLoop loop;
            QTimer::singleShot(3500, &loop, [&]() {
                describe(QStringLiteral("afterExternal"), context->alarms->snapshot(),
                         context->alarmsPath);
                lines << QStringLiteral("external_changed=%1").arg(changedCount);
                context->applyDataPath(
                    target, AppContext::DataPathPersistence::ContextOnly);
            });
            QTimer::singleShot(5000, &loop, [&]() {
                describe(QStringLiteral("afterSwitch"), context->alarms->snapshot(),
                         context->alarmsPath);
                lines << QStringLiteral("switch_changed=%1").arg(changedCount);
                loop.quit();
            });
            loop.exec();
            lines << QStringLiteral("target=%1").arg(target);
        }
        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-edit <报告> [PNG 目录]：走一遍页 / 闹钟的增删改（真实写事务）。
    // 先建两页、删选中页验相邻页，再留下一页「重启页」+ 一条闹钟供重启核对；
    // 给了 PNG 目录时顺带抓新增 / 编辑闹钟、页设置与删除确认四张图。**会写盘**，用隔离 APPDATA。
    const int alarmEditArg = int(probeArgs.indexOf(QStringLiteral("--debug-alarm-edit")));
    if (alarmEditArg >= 0 && alarmEditArg + 1 < args.size() && context != nullptr
        && context->alarms != nullptr) {
        const QString report = args.at(alarmEditArg + 1);
        QString pngDir;
        if (alarmEditArg + 2 < args.size() && !args.at(alarmEditArg + 2).startsWith('-')) {
            pngDir = args.at(alarmEditArg + 2);
        }
        QStringList lines;
        AlarmRepository &repository = *context->alarms;
        const auto record = [&lines](const QString &name, const AlarmMutationResult &result) {
            lines << QStringLiteral("%1=%2%3")
                         .arg(name, result.success ? QStringLiteral("ok") : QStringLiteral("failed"))
                         .arg(result.success || result.error.isEmpty()
                                  ? QString()
                                  : QStringLiteral(" error=%1").arg(result.error));
            if (!result.id.isEmpty()) {
                lines << QStringLiteral("%1_id=%2").arg(name, result.id);
            }
        };

        const AlarmsSnapshot before = repository.snapshot();
        lines << QStringLiteral("before_pages=%1 selected=%2")
                     .arg(before.pages.size())
                     .arg(before.selectedPageId);

        const AlarmMutationResult pageA = repository.addPage(QStringLiteral("探针甲"));
        record(QStringLiteral("add_page_a"), pageA);
        const AlarmMutationResult pageB = repository.addPage(QStringLiteral("探针乙"));
        record(QStringLiteral("add_page_b"), pageB);
        record(QStringLiteral("rename_page_b"),
               repository.renamePage(pageB.id, QStringLiteral("探针乙改")));
        record(QStringLiteral("page_off"), repository.setPageEnabled(pageB.id, false));
        record(QStringLiteral("page_on"), repository.setPageEnabled(pageB.id, true));

        record(QStringLiteral("select_a"), repository.setSelectedPage(pageA.id));
        record(QStringLiteral("delete_selected_page"), repository.deletePage(pageA.id));
        lines << QStringLiteral("selected_after_delete=%1 expect=%2")
                     .arg(repository.selectedPageId(), pageB.id);
        record(QStringLiteral("delete_page_b"), repository.deletePage(pageB.id));

        const AlarmMutationResult finalPage = repository.addPage(QStringLiteral("重启页"));
        record(QStringLiteral("final_add_page"), finalPage);
        const AlarmMutationResult finalAlarm =
            repository.addAlarm(finalPage.id, QStringLiteral("08:30"),
                                QStringLiteral("重启闹钟"), QStringLiteral("音效二"), false);
        record(QStringLiteral("final_add_alarm"), finalAlarm);
        lines << QStringLiteral("final_alarm_enabled_after_add=%1")
                     .arg(repository.snapshot()
                              .page(finalPage.id)
                              ->alarms.first()
                              .enabled
                          ? 1
                          : 0);
        record(QStringLiteral("final_update_alarm"),
               repository.updateAlarm(finalAlarm.id, QStringLiteral("08:35"),
                                      QStringLiteral("重启闹钟改"), QStringLiteral("音效三"),
                                      true));
        lines << QStringLiteral("final_alarm_enabled_after_edit=%1")
                     .arg(repository.snapshot()
                              .page(finalPage.id)
                              ->alarms.first()
                              .enabled
                          ? 1
                          : 0);
        record(QStringLiteral("final_delete_probe_page"),
               repository.deletePage(before.pages.first().id));
        lines << QStringLiteral("after_pages=%1 selected=%2")
                     .arg(repository.snapshot().pages.size())
                     .arg(repository.selectedPageId());

        // ---- 04：上限 / 页名 / 文本 / 音效 / 非法时间 / 坏文件 .bak / 写失败 ----
        AlarmPageWidget *alarmPage =
            window.homePage() != nullptr ? window.homePage()->alarmPage() : nullptr;
        const auto showAlarmPage = [&window, alarmPage]() {
            if (window.homePage() != nullptr) {
                window.homePage()->setMode(HomeMode::Alarm);
            }
            QMetaObject::invokeMethod(&window, "showPage", Q_ARG(int, 0));
            QCoreApplication::processEvents();
            if (alarmPage != nullptr) {
                alarmPage->reload();
            }
            QCoreApplication::processEvents();
        };
        showAlarmPage();

        const auto snapshotNow = [&repository]() { return repository.snapshot(); };
        const auto fileBytes = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const auto writeBytes = [](const QString &path, const QByteArray &bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
                   && file.write(bytes) == bytes.size();
        };

        record(QStringLiteral("add_page_blank_name"), repository.addPage(QStringLiteral("   ")));
        record(QStringLiteral("add_page_duplicate"), repository.addPage(QStringLiteral("重启页")));
        record(QStringLiteral("add_page_long_name"),
               repository.addPage(QStringLiteral("字").repeated(17)));
        lines << QStringLiteral("default_new_page_name=%1")
                     .arg(defaultNewPageName(snapshotNow()));
        lines << QStringLiteral("default_new_alarm_time=%1").arg(alarmDefaultTime());

        while (snapshotNow().pages.size() < kMaxAlarmPages) {
            const AlarmMutationResult added = repository.addPage(defaultNewPageName(snapshotNow()));
            if (!added.success) {
                lines << QStringLiteral("fill_pages_failed=%1").arg(added.error);
                break;
            }
        }
        lines << QStringLiteral("page_count_at_limit=%1").arg(snapshotNow().pages.size());
        record(QStringLiteral("add_page_over_limit"), repository.addPage(QStringLiteral("第九页")));

        // 文本 / 音效 / 时间在还没装满的页上验，错误原因才各自说清楚。
        const QString limitPageId = repository.selectedPageId();
        record(QStringLiteral("alarm_label_too_long"),
               repository.addAlarm(limitPageId, QStringLiteral("10:01"),
                                   QStringLiteral("文").repeated(25), QStringLiteral("音效一")));
        record(QStringLiteral("alarm_unknown_sound"),
               repository.addAlarm(limitPageId, QStringLiteral("10:02"), QStringLiteral("坏"),
                                   QStringLiteral("无")));
        record(QStringLiteral("alarm_bad_time"),
               repository.addAlarm(limitPageId, QStringLiteral("7:00"), QStringLiteral("坏"),
                                   QStringLiteral("音效一")));

        while (true) {
            const AlarmsSnapshot snap = snapshotNow();
            const AlarmPage *page = snap.page(limitPageId);
            if (page == nullptr || page->alarms.size() >= kMaxAlarmsPerPage) {
                break;
            }
            const int index = page->alarms.size();
            const AlarmMutationResult added = repository.addAlarm(
                limitPageId, QStringLiteral("09:%1").arg(index, 2, 10, QLatin1Char('0')),
                QStringLiteral("上限 %1").arg(index), QStringLiteral("音效一"));
            if (!added.success) {
                lines << QStringLiteral("fill_alarms_failed=%1").arg(added.error);
                break;
            }
        }
        const AlarmsSnapshot limitSnapshot = snapshotNow();
        const AlarmPage *limitPage = limitSnapshot.page(limitPageId);
        lines << QStringLiteral("alarm_count_at_limit=%1")
                     .arg(limitPage != nullptr ? limitPage->alarms.size() : -1);
        record(QStringLiteral("add_alarm_over_limit"),
               repository.addAlarm(limitPageId, QStringLiteral("10:00"), QStringLiteral("多"),
                                   QStringLiteral("音效一")));

        // 非法 Time：手改文件才可能出现；读侧保留原串，界面标红、单条开关禁用。
        QTemporaryDir invalidTimeDir;
        const QString invalidTimePath = invalidTimeDir.filePath(QStringLiteral("alarms.json"));
        writeBytes(invalidTimePath, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "bad-page",
  "Pages": [ { "Id": "bad-page", "Name": "坏时间页", "Enabled": true, "Alarms": [
    { "Id": "bad-alarm", "Time": "7:00", "Label": "", "Sound": "音效一", "Enabled": true }
  ] } ]
})"));
        const QString originalAlarmsPath = context->alarmsPath;
        context->alarmsPath = invalidTimePath;
        repository.reload();
        showAlarmPage();
        const AlarmsSnapshot invalidSnapshot = snapshotNow();
        const AlarmPage *invalidPage = invalidSnapshot.selectedPage();
        const bool invalidTimeFlag =
            invalidPage != nullptr && !invalidPage->alarms.isEmpty()
            && !invalidPage->alarms.first().timeValid;
        lines << QStringLiteral("invalid_time_time_valid=%1").arg(invalidTimeFlag ? 0 : 1);
        const auto invalidSwitch = alarmPage != nullptr
                                       ? alarmPage->findChild<QWidget *>(
                                             QStringLiteral("alarmRowEnabled"))
                                       : nullptr;
        lines << QStringLiteral("invalid_time_switch_enabled=%1 tooltip=%2")
                     .arg(invalidSwitch != nullptr && invalidSwitch->isEnabled() ? 1 : 0)
                     .arg(invalidSwitch != nullptr ? invalidSwitch->toolTip() : QString());
        QString invalidFallback;
        if (invalidPage != nullptr && !invalidPage->alarms.isEmpty()) {
            AlarmEditDialog dialog(&invalidPage->alarms.first());
            invalidFallback = dialog.time();
        }
        const QTime fallbackClock = QTime::fromString(invalidFallback, QStringLiteral("HH:mm"));
        const bool fallbackValid = fallbackClock.isValid()
                                   && fallbackClock.toString(QStringLiteral("HH:mm"))
                                          == invalidFallback;
        lines << QStringLiteral("invalid_time_edit_fallback=%1 valid=%2")
                     .arg(invalidFallback, fallbackValid ? QStringLiteral("1")
                                                         : QStringLiteral("0"));
        context->alarmsPath = originalAlarmsPath;
        repository.reload();
        showAlarmPage();

        // 坏文件：原文件不动、横幅说清楚；第一次保存前生成 `.bak`（覆盖旧备份）。
        QTemporaryDir badFileDir;
        const QString badFilePath = badFileDir.filePath(QStringLiteral("alarms.json"));
        const QByteArray badBytes = QByteArrayLiteral("{ \"Version\": 1, \"Pages\": [");
        writeBytes(badFilePath, badBytes);
        context->alarmsPath = badFilePath;
        repository.reload();
        showAlarmPage();
        const AlarmsSnapshot badSnapshot = snapshotNow();
        lines << QStringLiteral("bad_file_load_error=%1 pages=%2")
                     .arg(badSnapshot.loadError.isEmpty() ? 0 : 1)
                     .arg(badSnapshot.pages.size());
        const AlarmMutationResult badSaved = repository.addPage(QStringLiteral("备份页"));
        const QByteArray backupBytes =
            fileBytes(badFileDir.filePath(QStringLiteral("alarms.json.bak")));
        lines << QStringLiteral("bad_file_first_save=%1 bak_matches_original=%2")
                     .arg(badSaved.success ? 1 : 0)
                     .arg(backupBytes == badBytes ? 1 : 0);
        context->alarmsPath = originalAlarmsPath;
        repository.reload();
        showAlarmPage();

        // 写失败：只读文件上的开关失败要带回核心原因；快照仍是真实状态。
        QTemporaryDir writeFailDir;
        const QString failPath = writeFailDir.filePath(QStringLiteral("alarms.json"));
        writeBytes(failPath, QByteArrayLiteral(R"({
  "Version": 1,
  "SelectedPageId": "fail-page",
  "Pages": [ { "Id": "fail-page", "Name": "失败页", "Enabled": true, "Alarms": [
    { "Id": "fail-alarm", "Time": "07:00", "Label": "被写失败", "Sound": "音效一", "Enabled": true }
  ] } ]
})"));
        context->alarmsPath = failPath;
        repository.reload();
        QFile::setPermissions(failPath, QFileDevice::ReadOwner | QFileDevice::ReadUser
                                            | QFileDevice::ReadGroup | QFileDevice::ReadOther);
        const AlarmMutationResult failedSwitch =
            repository.setAlarmEnabled(QStringLiteral("fail-alarm"), false);
        const bool failedSwitchStayedOn = [&repository]() {
            const AlarmsSnapshot snap = repository.snapshot();
            const AlarmPage *page = snap.page(QStringLiteral("fail-page"));
            return page != nullptr && !page->alarms.isEmpty() && page->alarms.first().enabled;
        }();
        const QString saveFailureDetail =
            saveFailureText(QStringLiteral("这次修改没能保存"), failedSwitch.error);
        lines << QStringLiteral("write_failure_ok=%1 snapshot_enabled=%2 error=%3")
                     .arg(failedSwitch.success ? 0 : 1)
                     .arg(failedSwitchStayedOn ? 1 : 0)
                     .arg(failedSwitch.error);
        QFile::setPermissions(failPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                            | QFileDevice::ReadUser | QFileDevice::WriteUser
                                            | QFileDevice::ReadGroup | QFileDevice::ReadOther);
        context->alarmsPath = originalAlarmsPath;
        repository.reload();
        showAlarmPage();

        if (!pngDir.isEmpty() && QDir().mkpath(pngDir)) {
            const QString themeSuffix =
                jiwei::Theme::isDark() ? QStringLiteral("-dark") : QString();
            const auto grabDialog = [&pngDir](QDialog *dialog, const QString &file) {
                dialog->show();
                QCoreApplication::processEvents();
                dialog->grab().save(QDir(pngDir).filePath(file));
                dialog->close();
                delete dialog;
            };
            Alarm sample;
            sample.time = QStringLiteral("07:05");
            sample.timeValid = true;
            sample.label = QStringLiteral("起床");
            sample.sound = QStringLiteral("音效一");
            sample.enabled = true;
            grabDialog(new AlarmEditDialog(nullptr),
                       QStringLiteral("alarms-03-add%1.png").arg(themeSuffix));
            grabDialog(new AlarmEditDialog(&sample),
                       QStringLiteral("alarms-03-edit%1.png").arg(themeSuffix));
            grabDialog(new PageSettingsDialog(QStringLiteral("休闲"), 3, true, true),
                       QStringLiteral("alarms-03-page-settings%1.png").arg(themeSuffix));
            grabDialog(new PageSettingsDialog(QStringLiteral("日常"), 0, false, true),
                       QStringLiteral("alarms-03-page-last%1.png").arg(themeSuffix));
            auto *confirm = new ConfirmDialog(
                QStringLiteral("删除页"),
                QStringLiteral("删除页「休闲」？页内 3 条闹钟会一起删除，不能撤销。"),
                QStringLiteral("删除"), nullptr, 200, QStringLiteral("取消"), true);
            grabDialog(confirm,
                       QStringLiteral("alarms-03-delete-confirm%1.png").arg(themeSuffix));

            // 04：上限禁用 + tooltip（整窗截屏，tooltip 是独立顶层窗，不能用 widget.grab）。
            const auto grabWithTooltip = [&window, &pngDir](QWidget *anchor, const QString &text,
                                                            const QString &file) {
                if (anchor == nullptr) {
                    return false;
                }
                window.raise();
                window.activateWindow();
                QApplication::setActiveWindow(&window);
                QCoreApplication::processEvents();
                const QPoint position =
                    anchor->mapToGlobal(QPoint(anchor->width() / 2, anchor->height()));
                QToolTip::showText(position, text, anchor, anchor->rect(), 4000);
                QEventLoop wait;
                QTimer::singleShot(80, &wait, &QEventLoop::quit);
                wait.exec();
                QWidget *tip = nullptr;
                for (QWidget *top : QApplication::topLevelWidgets()) {
                    if (top->isVisible() && top->windowType() == Qt::ToolTip) {
                        tip = top;
                    }
                }
                QPixmap shot = window.grab();
                if (tip != nullptr) {
                    const QPoint tipOffset =
                        tip->mapToGlobal(QPoint(0, 0)) - window.mapToGlobal(QPoint(0, 0));
                    QPainter painter(&shot);
                    painter.drawPixmap(tipOffset, tip->grab());
                }
                QToolTip::hideText();
                return shot.save(QDir(pngDir).filePath(file));
            };

            showAlarmPage();
            if (alarmPage != nullptr) {
                if (auto *addPageButton =
                        alarmPage->findChild<QPushButton *>(QStringLiteral("alarmPageAdd"))) {
                    lines << QStringLiteral("page_limit_button_enabled=%1 tooltip=%2")
                                 .arg(addPageButton->isEnabled() ? 1 : 0)
                                 .arg(addPageButton->toolTip());
                    grabWithTooltip(addPageButton, addPageButton->toolTip(),
                                    QStringLiteral("alarms-04-limit-pages%1.png")
                                        .arg(themeSuffix));
                }
                if (auto *scroll =
                        alarmPage->findChild<QScrollArea *>(QStringLiteral("alarmContentScroll"))) {
                    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                    QCoreApplication::processEvents();
                }
                if (auto *addRow =
                        alarmPage->findChild<QPushButton *>(QStringLiteral("alarmAddRow"))) {
                    lines << QStringLiteral("alarm_limit_button_enabled=%1 tooltip=%2")
                                 .arg(addRow->isEnabled() ? 1 : 0)
                                 .arg(addRow->toolTip());
                    grabWithTooltip(addRow, addRow->toolTip(),
                                    QStringLiteral("alarms-04-limit-alarms%1.png")
                                        .arg(themeSuffix));
                }
            }

            auto *nameErrorDialog =
                new PageSettingsDialog(QStringLiteral("日常"), 0, false, false);
            nameErrorDialog->setExplanation(QStringLiteral("已经有同名页「日常」"));
            grabDialog(nameErrorDialog,
                       QStringLiteral("alarms-04-page-name-error%1.png").arg(themeSuffix));

            context->alarmsPath = invalidTimePath;
            repository.reload();
            showAlarmPage();
            window.grab().save(
                QDir(pngDir).filePath(QStringLiteral("alarms-04-invalid-time%1.png")
                                          .arg(themeSuffix)));
            context->alarmsPath = originalAlarmsPath;
            repository.reload();
            showAlarmPage();

            writeBytes(badFilePath, badBytes);
            context->alarmsPath = badFilePath;
            repository.reload();
            showAlarmPage();
            window.grab().save(
                QDir(pngDir).filePath(QStringLiteral("alarms-04-bad-file%1.png")
                                          .arg(themeSuffix)));
            context->alarmsPath = originalAlarmsPath;
            repository.reload();
            showAlarmPage();

            grabDialog(new MessageBoxWindow(QStringLiteral("保存失败"), saveFailureDetail),
                       QStringLiteral("alarms-04-save-failure%1.png").arg(themeSuffix));

            lines << QStringLiteral("screenshots_dir=%1").arg(pngDir);
        }

        // 清掉 04 为上限 / 截图加的页，保留 03 留下的「重启页」+ 一条闹钟供重启核对。
        const AlarmsSnapshot cleanupSnapshot = repository.snapshot();
        for (const AlarmPage &page : cleanupSnapshot.pages) {
            if (page.id != finalPage.id) {
                repository.deletePage(page.id);
            }
        }
        repository.setSelectedPage(finalPage.id);
        const AlarmsSnapshot restartSnapshot = repository.snapshot();
        const AlarmPage *restartPage = restartSnapshot.page(finalPage.id);
        lines << QStringLiteral("restart_page_state=pages:%1 alarms:%2")
                     .arg(restartSnapshot.pages.size())
                     .arg(restartPage != nullptr ? restartPage->alarms.size() : 0);

        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-tick <报告>：假时钟序列 + 假快照，逐条打印
    // now / selected / catchUpFrom / dueIds / skipped / lastFired / clockMode。
    const int alarmTickArg = int(probeArgs.indexOf(QStringLiteral("--debug-alarm-tick")));
    if (alarmTickArg >= 0 && alarmTickArg + 1 < args.size()) {
        const QString report = args.at(alarmTickArg + 1);
        QStringList lines;
        const QDate day(2026, 11, 2);
        const auto at = [&day](int hour, int minute, int second = 0) {
            return QDateTime(day, QTime(hour, minute, second));
        };

        {
            QDateTime now = at(7, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("startup"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 3, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("startup-beyond-grace"), scheduler, snapshot, {});
        }
        {
            // 进程重启：持久化的 LastFired 已是今天 07:00，07:01 启动不重复。
            QDateTime now = at(7, 1, 0);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            QHash<QString, FiredMark> fired;
            fired.insert(QStringLiteral("a1"),
                         FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")});
            snapshot.pages[0].alarms[0].lastFired = fired.value(QStringLiteral("a1"));
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("startup-restart-dedup"), scheduler, snapshot,
                           fired);
        }
        {
            QDateTime now = at(6, 59, 59);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("minus-1s"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 0, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("exact"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 0, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 0, 59);
            scheduler.tickCoarse();
            now = at(7, 1, 59);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("plus-119s"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 0, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 1, 0);
            scheduler.tickCoarse();
            now = at(7, 2, 1);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("plus-121s"), scheduler, snapshot, {});
        }
        {
            const QDateTime now(QDate(2026, 11, 2), QTime(0, 0, 30));
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("23:59"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("cross-midnight"), scheduler, snapshot, {});
        }
        {
            // 23:59 已在 00:00:30 补响并写入「昨天 23:59」；再启动 / 再拍都不重复。
            const QDateTime now(QDate(2026, 11, 2), QTime(0, 0, 30));
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("23:59"))});
            QHash<QString, FiredMark> fired;
            fired.insert(QStringLiteral("a1"),
                         FiredMark{QStringLiteral("2026-11-01"), QStringLiteral("23:59")});
            snapshot.pages[0].alarms[0].lastFired = fired.value(QStringLiteral("a1"));
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("cross-midnight-dedup"), scheduler, snapshot,
                           fired);
        }
        {
            QDateTime now = at(7, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00")),
                              tickAlarm(QStringLiteral("a2"), QStringLiteral("07:00")),
                              tickAlarm(QStringLiteral("a3"), QStringLiteral("07:01"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("same-minute-merge"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), false,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("page-off"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"),
                                        /*enabled=*/false)});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("single-disabled"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("7:00"),
                                        /*enabled=*/true, /*timeValid=*/false)});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("invalid-time"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 1, 0);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmPage other;
            other.id = QStringLiteral("page-2");
            other.name = QStringLiteral("休闲");
            snapshot.pages.append(other);
            snapshot.selectedPageId = QStringLiteral("page-2");
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            appendTickLine(lines, QStringLiteral("unselected-page"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(7, 0, 30);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            QHash<QString, FiredMark> fired;
            fired.insert(QStringLiteral("a1"),
                         FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")});
            snapshot.pages[0].alarms[0].lastFired = fired.value(QStringLiteral("a1"));
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 0, 20);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("clock-rollback"), scheduler, snapshot, fired);
        }
        {
            QDateTime now = at(7, 0, 0);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            QHash<QString, FiredMark> fired;
            fired.insert(QStringLiteral("a1"),
                         FiredMark{QStringLiteral("2026-11-02"), QStringLiteral("07:00")});
            snapshot.pages[0].alarms[0].lastFired = fired.value(QStringLiteral("a1"));
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 1, 0);
            snapshot.pages[0].alarms[0].time = QStringLiteral("07:01");
            scheduler.snapshotChanged();
            appendTickLine(lines, QStringLiteral("time-change"), scheduler, snapshot, fired);
        }
        {
            QDateTime now = at(6, 59, 0);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmPage other;
            other.id = QStringLiteral("page-2");
            other.name = QStringLiteral("休闲");
            snapshot.pages.append(other);
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 1, 0);
            snapshot.selectedPageId = QStringLiteral("page-2");
            scheduler.snapshotChanged();
            now = at(7, 1, 10);
            snapshot.selectedPageId = QStringLiteral("page-1");
            scheduler.snapshotChanged();
            appendTickLine(lines, QStringLiteral("page-switch"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(6, 59, 59);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 0, 30);
            snapshot.pages[0].enabled = false;
            scheduler.snapshotChanged();
            now = at(7, 0, 40);
            snapshot.pages[0].enabled = true;
            scheduler.snapshotChanged();
            appendTickLine(lines, QStringLiteral("master-switch"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(6, 50, 0);
            AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 1, 0);
            snapshot.pages[0].alarms[0].label = QStringLiteral("起床");
            scheduler.snapshotChanged();
            appendTickLine(lines, QStringLiteral("label-change"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(6, 50, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 1, 0);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("resume"), scheduler, snapshot, {});
        }
        {
            QDateTime now = at(6, 50, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 3, 0);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("resume-beyond-grace"), scheduler, snapshot, {});
        }
        {
            // 普通粗拍（60s，未超过 resumeGap 90s）：不把这一拍当休眠，cutoff 保持。
            QDateTime now = at(6, 59, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 0, 0);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("normal-coarse-tick"), scheduler, snapshot, {});
        }
        {
            // 1 小时休眠后 07:01 醒来：gap 超过 resumeGap → 按休眠补 07:00。
            QDateTime now = at(6, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 1, 0);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("resume-one-hour"), scheduler, snapshot, {});
        }
        {
            // 1 小时休眠后 07:03 醒来：超过 2 分钟宽限 → 跳过。
            QDateTime now = at(6, 1, 0);
            const AlarmsSnapshot snapshot =
                tickSnapshot(QStringLiteral("page-1"), true,
                             {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
            AlarmScheduler scheduler([&snapshot]() { return snapshot; },
                                     [&now]() { return now; });
            scheduler.start();
            now = at(7, 3, 0);
            scheduler.tickCoarse();
            appendTickLine(lines, QStringLiteral("resume-one-hour-beyond"), scheduler, snapshot,
                           {});
        }

        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-catchup <报告>：真实仓库（隔离 APPDATA / 临时 alarms.json）+ 假时钟，
    // 模拟进程启动 / 重启 / 1 小时休眠 / 跨日 / 回拨 / 改时间，验补响与去重。
    const int alarmCatchupArg = int(probeArgs.indexOf(QStringLiteral("--debug-alarm-catchup")));
    if (alarmCatchupArg >= 0 && alarmCatchupArg + 1 < args.size() && context != nullptr
        && context->alarms != nullptr) {
        const QString report = args.at(alarmCatchupArg + 1);
        QStringList lines;
        AlarmRepository &repository = *context->alarms;
        const QString originalPath = context->alarmsPath;
        QVector<QTemporaryDir *> dirs;

        struct Seed
        {
            QString pageId;
            QString alarmId;
        };
        struct Run
        {
            QVector<QVector<AlarmOccurrence>> groups;
            QString mode;
            QDateTime now;
            QDateTime cutoff;
        };

        const auto day = [](int dayOfMonth, int hour, int minute, int second = 0) {
            return QDateTime(QDate(2026, 11, dayOfMonth), QTime(hour, minute, second));
        };
        const auto seedAlarm = [&](const QString &time) {
            auto *dir = new QTemporaryDir;
            dirs.append(dir);
            context->alarmsPath = dir->filePath(QStringLiteral("alarms.json"));
            repository.reload();
            const QString pageId = repository.snapshot().selectedPageId;
            const AlarmMutationResult added =
                repository.addAlarm(pageId, time, QStringLiteral("起床"), QStringLiteral("音效一"));
            return Seed{pageId, added.id};
        };
        const auto persisted = [&]() {
            QHash<QString, FiredMark> marks;
            for (const AlarmPage &page : repository.snapshot().pages) {
                for (const Alarm &alarm : page.alarms) {
                    if (!alarm.lastFired.isEmpty()) {
                        marks.insert(alarm.id, alarm.lastFired);
                    }
                }
            }
            return lastFiredText(marks);
        };
        const auto dueText = [](const QVector<QVector<AlarmOccurrence>> &groups) {
            QStringList values;
            for (const QVector<AlarmOccurrence> &group : groups) {
                for (const AlarmOccurrence &occurrence : group) {
                    values << QStringLiteral("%1@%2 %3")
                                  .arg(occurrence.alarmId,
                                       occurrence.dueDate.toString(QStringLiteral("yyyy-MM-dd")),
                                       occurrence.dueTime.toString(QStringLiteral("HH:mm")));
                }
            }
            return values.isEmpty() ? QStringLiteral("none") : values.join(QLatin1Char(','));
        };
        QDateTime now = day(2, 6, 0);
        const auto run = [&](const QDateTime &start, const QDateTime &later, bool tickCoarse) {
            now = start;
            Run result;
            AlarmScheduler scheduler([&repository]() { return repository.snapshot(); },
                                     [&now]() { return now; });
            QObject::connect(&scheduler, &AlarmScheduler::due,
                             [&result](const QVector<AlarmOccurrence> &group) {
                                 result.groups.append(group);
                             });
            scheduler.start();
            if (tickCoarse) {
                now = later;
                scheduler.tickCoarse();
            }
            result.mode = scheduler.lastClockMode();
            result.now = scheduler.lastNow();
            result.cutoff = scheduler.lastCatchUpFrom();
            return result;
        };
        const auto markAll = [&](const QVector<QVector<AlarmOccurrence>> &groups) {
            QVector<AlarmFiredMark> marks;
            for (const QVector<AlarmOccurrence> &group : groups) {
                for (const AlarmOccurrence &occurrence : group) {
                    marks.append(AlarmFiredMark{
                        occurrence.alarmId,
                        occurrence.dueDate.toString(QStringLiteral("yyyy-MM-dd")),
                        occurrence.dueTime.toString(QStringLiteral("HH:mm"))});
                }
            }
            if (!marks.isEmpty()) {
                repository.markFired(marks);
            }
        };
        const auto emitLine = [&lines, &persisted, &dueText](const QString &name, const Run &run) {
            lines << QStringLiteral("case=%1 now=%2 mode=%3 cutoff=%4 due=%5 lastFired=%6")
                         .arg(name,
                              run.now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), run.mode,
                              run.cutoff.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                              dueText(run.groups), persisted());
        };

        // 启动：07:01 补 07:00；写 LastFired 后重启不重复。
        seedAlarm(QStringLiteral("07:00"));
        const Run startupCatch = run(day(2, 7, 1, 0), {}, false);
        emitLine(QStringLiteral("startup-catch"), startupCatch);
        markAll(startupCatch.groups);
        const Run restart = run(day(2, 7, 1, 0), {}, false);
        emitLine(QStringLiteral("restart-after-fire"), restart);

        // 07:03 启动：超过宽限，跳过。
        seedAlarm(QStringLiteral("07:00"));
        emitLine(QStringLiteral("startup-beyond-grace"), run(day(2, 7, 3, 0), {}, false));

        // 1 小时休眠：07:01 醒来补 07:00；07:03 醒来跳过。
        seedAlarm(QStringLiteral("07:00"));
        emitLine(QStringLiteral("sleep-one-hour-catch"),
                 run(day(2, 6, 1, 0), day(2, 7, 1, 0), true));
        seedAlarm(QStringLiteral("07:00"));
        emitLine(QStringLiteral("sleep-one-hour-beyond"),
                 run(day(2, 6, 1, 0), day(2, 7, 3, 0), true));

        // 跨日：23:59 在 00:00:30 补一次（应响日 = 昨天），重启不重复。
        seedAlarm(QStringLiteral("23:59"));
        const Run midnight = run(day(2, 0, 0, 30), {}, false);
        emitLine(QStringLiteral("cross-midnight-catch"), midnight);
        markAll(midnight.groups);
        emitLine(QStringLiteral("cross-midnight-restart"), run(day(2, 0, 0, 30), {}, false));

        // 时钟回拨：同一应响日已解决，再拍不重复。
        seedAlarm(QStringLiteral("07:00"));
        {
            now = day(2, 7, 0, 30);
            QVector<QVector<AlarmOccurrence>> groups;
            AlarmScheduler scheduler([&repository]() { return repository.snapshot(); },
                                     [&now]() { return now; });
            QObject::connect(&scheduler, &AlarmScheduler::due,
                             [&groups](const QVector<AlarmOccurrence> &group) {
                                 groups.append(group);
                             });
            scheduler.start();
            markAll(groups);
            for (const QVector<AlarmOccurrence> &group : groups) {
                scheduler.resolve(group, true);
            }
            const int before = groups.size();
            now = day(2, 7, 0, 20);
            scheduler.tickCoarse();
            lines << QStringLiteral("case=clock-rollback mode=%1 cutoff=%2 newDue=%3 lastFired=%4")
                         .arg(scheduler.lastClockMode(),
                              scheduler.lastCatchUpFrom().toString(
                                  QStringLiteral("yyyy-MM-dd HH:mm:ss")))
                         .arg(groups.size() - before)
                         .arg(persisted());
        }

        // 改时间：旧时刻已响过，新时刻（今天）仍可再响。
        const Seed changed = seedAlarm(QStringLiteral("07:00"));
        {
            now = day(2, 7, 0, 30);
            QVector<QVector<AlarmOccurrence>> groups;
            AlarmScheduler scheduler([&repository]() { return repository.snapshot(); },
                                     [&now]() { return now; });
            QObject::connect(&scheduler, &AlarmScheduler::due,
                             [&groups](const QVector<AlarmOccurrence> &group) {
                                 groups.append(group);
                             });
            scheduler.start();
            markAll(groups);
            for (const QVector<AlarmOccurrence> &group : groups) {
                scheduler.resolve(group, true);
            }
            repository.updateAlarm(changed.alarmId, QStringLiteral("07:05"),
                                   QStringLiteral("起床"), QStringLiteral("音效一"));
            emitLine(QStringLiteral("time-change"),
                     run(day(2, 7, 5, 0), {}, false));
        }

        // 启动使用持久化的选中页：B 页有 07:00，但选中的 A 页为空 → 不补。
        {
            auto *dir = new QTemporaryDir;
            dirs.append(dir);
            context->alarmsPath = dir->filePath(QStringLiteral("alarms.json"));
            repository.reload();
            const QString pageA = repository.snapshot().selectedPageId;
            const AlarmMutationResult pageB = repository.addPage(QStringLiteral("休闲"));
            repository.addAlarm(pageB.id, QStringLiteral("07:00"), QStringLiteral("起床"),
                                QStringLiteral("音效一"));
            repository.setSelectedPage(pageA);
            emitLine(QStringLiteral("startup-selected-page"),
                     run(day(2, 7, 1, 0), {}, false));
        }

        context->alarmsPath = originalPath;
        repository.reload();
        qDeleteAll(dirs);

        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-ring <报告>：假时钟 + 假音频 / 仓库端口注入一组 due，验响铃状态机。
    // 真实现（MainWindow）用的是同一份 AlarmRingController；这里只把时间 / 音频 / 标记换掉。
    const int alarmRingArg = int(probeArgs.indexOf(QStringLiteral("--debug-alarm-ring")));
    if (alarmRingArg >= 0 && alarmRingArg + 1 < args.size()) {
        const QString report = args.at(alarmRingArg + 1);
        QString pngDir;
        if (alarmRingArg + 2 < args.size() && !args.at(alarmRingArg + 2).startsWith('-')) {
            pngDir = args.at(alarmRingArg + 2);
        }
        QStringList lines;

        Alarm a1 = tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"));
        a1.label = QStringLiteral("起床");
        a1.sound = QStringLiteral("音效二");
        Alarm a2 = tickAlarm(QStringLiteral("a2"), QStringLiteral("07:01"));
        a2.label = QStringLiteral("开会");
        a2.sound = QStringLiteral("音效三");

        AlarmsSnapshot snapshot = tickSnapshot(QStringLiteral("page-1"), true, {a1, a2});
        const AlarmPage firstPage = snapshot.pages.first();
        AlarmPage other;
        other.id = QStringLiteral("page-2");
        other.name = QStringLiteral("休闲");
        other.enabled = true;
        snapshot.pages.append(other);

        QDateTime now = QDateTime(QDate(2026, 11, 2), QTime(7, 0, 0));
        bool soundEnabled = true;
        int timerArms = 0;
        int lastTimerMs = 0;
        std::function<void()> timeout;
        QStringList played;
        int stops = 0;
        int marks = 0;
        QVector<QPair<bool, int>> resolved; // fired, group size

        AlarmRingController ring(
            [&snapshot]() { return snapshot; },
            [&marks](const QVector<AlarmRingItem> &items, QString *error) {
                Q_UNUSED(error);
                marks += items.size();
                return true;
            },
            [&now]() { return now; });
        ring.setSoundEnabledSource([&soundEnabled]() { return soundEnabled; });
        ring.setSoundPort([&played](const QString &sound) { played << sound; },
                          [&stops]() { ++stops; });
        ring.setTimerArm([&](int milliseconds, std::function<void()> onTimeout) {
            ++timerArms;
            lastTimerMs = milliseconds;
            timeout = std::move(onTimeout);
        });
        ring.setResolve([&resolved](const QVector<AlarmOccurrence> &group, bool fired) {
            resolved.append({fired, group.size()});
        });

        const auto dueA1 = [&]() {
            return QVector<AlarmOccurrence>{
                AlarmOccurrence{QStringLiteral("a1"), QDate(2026, 11, 2), QTime(7, 0)}};
        };
        const auto dueA2 = [&]() {
            return QVector<AlarmOccurrence>{
                AlarmOccurrence{QStringLiteral("a2"), QDate(2026, 11, 2), QTime(7, 1)}};
        };
        const auto appendRing = [&lines, &ring, &now](const QString &name) {
            const AlarmRing state = ring.state();
            QStringList items;
            for (const AlarmRingItem &item : state.items) {
                items << QStringLiteral("%1@%2 %3")
                             .arg(item.alarmId,
                                  item.dueTime.toString(QStringLiteral("HH:mm")), item.label);
            }
            const qint64 remaining =
                state.isRinging() ? now.msecsTo(state.deadline) : qint64(0);
            const QString resolvedFile =
                state.soundName.isEmpty()
                    ? QStringLiteral("none")
                    : AudioService::instance().alarmFilePath(state.soundName);
            lines << QStringLiteral(
                         "case=%1 ringing=%2 pageId=%3 pageName=%4 items=%5:%6 soundName=%7 "
                         "resolvedFile=%8 soundEnabled=%9 remainingMs=%10")
                         .arg(name)
                         .arg(state.isRinging() ? 1 : 0)
                         .arg(state.pageId, state.pageName)
                         .arg(state.items.size())
                         .arg(items.isEmpty() ? QStringLiteral("none")
                                              : items.join(QLatin1Char('|')))
                         .arg(state.soundName.isEmpty() ? QStringLiteral("none")
                                                        : state.soundName)
                         .arg(resolvedFile)
                         .arg(state.soundEnabled ? 1 : 0)
                         .arg(remaining);
        };

        ring.onDue(dueA1());
        appendRing(QStringLiteral("enter"));
        lines << QStringLiteral("timerArms=%1 timerMs=%2 marked=%3 played=%4 stopped=%5")
                     .arg(timerArms)
                     .arg(lastTimerMs)
                     .arg(marks)
                     .arg(played.join(QLatin1Char(',')))
                     .arg(stops);

        const QDateTime deadline = ring.state().deadline;
        now = now.addSecs(2);
        const int marksBeforeMerge = marks;
        ring.onDue(dueA2());
        appendRing(QStringLiteral("merge"));
        lines << QStringLiteral("merge_deadline_unchanged=%1 merge_new_marks=%2 items=%3")
                     .arg(ring.state().deadline == deadline ? 1 : 0)
                     .arg(marks - marksBeforeMerge)
                     .arg(ring.state().items.size());

        ring.closeRing();
        appendRing(QStringLiteral("manual-close"));
        lines << QStringLiteral("manual_close_stopped=%1").arg(stops);

        ring.onDue(dueA1());
        now = now.addSecs(10);
        if (timeout) {
            timeout();
        }
        appendRing(QStringLiteral("timeout-10s"));
        lines << QStringLiteral("timeout_stopped=%1").arg(stops);

        ring.onDue(dueA1());
        snapshot.selectedPageId = QStringLiteral("page-2");
        ring.refresh();
        appendRing(QStringLiteral("page-switch-stop"));
        snapshot.selectedPageId = QStringLiteral("page-1");

        ring.onDue(dueA1());
        snapshot.pages[0].enabled = false;
        ring.refresh();
        appendRing(QStringLiteral("page-off-stop"));
        snapshot.pages[0].enabled = true;

        ring.onDue(dueA1());
        snapshot.pages[0].alarms.removeFirst();
        ring.refresh();
        appendRing(QStringLiteral("delete-stop"));
        snapshot.pages[0].alarms = {a1, a2};

        soundEnabled = false;
        ring.onDue(dueA1());
        appendRing(QStringLiteral("sound-off"));
        lines << QStringLiteral("sound_off_plays=%1 stops=%2 marked=%3")
                     .arg(played.size())
                     .arg(stops)
                     .arg(marks);
        ring.closeRing();
        soundEnabled = true; // sound-off 这一段结束：后面几段都验"真的在出声"

        // 删页停：整页没了（核心会把选中页改成相邻页）。
        ring.onDue(dueA1());
        snapshot.pages.removeFirst();
        snapshot.selectedPageId = QStringLiteral("page-2");
        ring.refresh();
        appendRing(QStringLiteral("delete-page-stop"));
        snapshot.pages.prepend(firstPage);
        snapshot.selectedPageId = QStringLiteral("page-1");
        ring.closeRing();

        // 改文本 / 换音 / 改时间不打断这一轮：卡片跟随文本，音色与 deadline 不变。
        ring.onDue(dueA1());
        const QDateTime editDeadline = ring.state().deadline;
        const QString editSound = ring.state().soundName;
        const int editPlays = played.size();
        snapshot.pages[0].name = QStringLiteral("日常（改）");
        snapshot.pages[0].alarms[0].label = QStringLiteral("起床（改）");
        snapshot.pages[0].alarms[0].sound = QStringLiteral("音效三");
        snapshot.pages[0].alarms[0].time = QStringLiteral("08:00");
        ring.refresh();
        appendRing(QStringLiteral("edit-does-not-interrupt"));
        lines << QStringLiteral("edit_deadline_unchanged=%1 edit_sound_unchanged=%2 "
                                "edit_plays_unchanged=%3")
                     .arg(ring.state().deadline == editDeadline ? 1 : 0)
                     .arg(ring.state().soundName == editSound ? 1 : 0)
                     .arg(played.size() == editPlays ? 1 : 0);
        snapshot.pages[0] = firstPage;
        ring.closeRing();

        // 响铃中关总开关：立即停声，卡片与 10 秒继续；再打开不续响。
        ring.onDue(dueA1());
        const int masterPlays = played.size();
        const int masterStops = stops;
        const QDateTime masterDeadline = ring.state().deadline;
        soundEnabled = false;
        ring.reapplySoundSetting();
        appendRing(QStringLiteral("master-off-mid-ring"));
        lines << QStringLiteral("master_off_stopped=%1 plays_unchanged=%2 deadline_unchanged=%3")
                     .arg(stops > masterStops ? 1 : 0)
                     .arg(played.size() == masterPlays ? 1 : 0)
                     .arg(ring.state().deadline == masterDeadline ? 1 : 0);
        soundEnabled = true;
        ring.reapplySoundSetting();
        appendRing(QStringLiteral("master-back-on"));
        lines << QStringLiteral("master_back_plays_unchanged=%1")
                     .arg(played.size() == masterPlays ? 1 : 0);
        ring.closeRing();

        // 不在闹钟页 / 切到番茄钟 / 最小化 / 托盘：控制器没有这些输入，状态照常保持；
        // 10 秒内回来按 deadline 算剩余。
        ring.onDue(dueA1());
        now = now.addSecs(2);
        appendRing(QStringLiteral("not-on-alarm-page-2s"));
        lines << QStringLiteral("visibility_kept=%1 remaining_gt0=%2")
                     .arg(ring.isRinging() ? 1 : 0)
                     .arg(now.msecsTo(ring.state().deadline) > 0 ? 1 : 0);
        now = now.addSecs(3);
        appendRing(QStringLiteral("not-on-alarm-page-5s"));
        ring.closeRing();

        // 音频优先级：响铃期间自动提示音丢弃；试听 / 白噪音照常。
        lines << QStringLiteral("audio_auto_ring=%1 audio_preview_ring=%2 "
                                "audio_noise_ring=%3 audio_auto_idle=%4")
                     .arg(soundRequestAllowed(SoundRequest::Automatic, true) ? 1 : 0)
                     .arg(soundRequestAllowed(SoundRequest::Preview, true) ? 1 : 0)
                     .arg(soundRequestAllowed(SoundRequest::Noise, true) ? 1 : 0)
                     .arg(soundRequestAllowed(SoundRequest::Automatic, false) ? 1 : 0);

        AudioService &audio = AudioService::instance();
        audio.setNotificationVolume(0); // 探针不出声：两路都压到 0
        audio.setAlarmRinging(true);
        const qint64 dropsBefore = audio.automaticSlotDrops();
        const qint64 autoPlaysBefore = audio.automaticSlotPlays();
        const qint64 previewBefore = audio.previewPlays();
        audio.playTimerSound();
        audio.playGoalStatusSound(GoalStatusAction::Complete);
        audio.playSoundPreview(SoundSlot::Timer, 0);
        audio.playWhiteNoise();
        WhiteNoiseState noise;
        noise.name = QStringLiteral("春山鸟鸣");
        noise.enabled = true;
        noise.volume = 0;
        audio.updateWhiteNoiseState(noise);
        const bool noiseBeforeAlarm = audio.isWhiteNoisePlaying();
        audio.playAlarm(QStringLiteral("音效一"));
        lines << QStringLiteral("audio_ring_drops=%1 audio_ring_plays=%2 audio_preview_plays=%3")
                     .arg(audio.automaticSlotDrops() - dropsBefore)
                     .arg(audio.automaticSlotPlays() - autoPlaysBefore)
                     .arg(audio.previewPlays() - previewBefore);
        lines << QStringLiteral("audio_white_noise_before=%1 audio_white_noise_after=%2")
                     .arg(noiseBeforeAlarm ? 1 : 0)
                     .arg(audio.isWhiteNoisePlaying() ? 1 : 0);
        lines << QStringLiteral("audio_alarm_ringing=%1 audio_alarm_volume=%2 "
                                "audio_notification_volume=%3")
                     .arg(audio.alarmRinging() ? 1 : 0)
                     .arg(audio.alarmVolume())
                     .arg(audio.notificationVolume());
        audio.stopAlarm();
        audio.setAlarmRinging(false);
        const qint64 idlePlaysBefore = audio.automaticSlotPlays();
        audio.playTimerSound();
        lines << QStringLiteral("audio_idle_plays=%1")
                     .arg(audio.automaticSlotPlays() - idlePlaysBefore);
        audio.stopWhiteNoise();

        if (!pngDir.isEmpty() && QDir().mkpath(pngDir) && window.homePage() != nullptr
            && window.homePage()->alarmPage() != nullptr) {
            window.homePage()->setMode(HomeMode::Alarm);
            QMetaObject::invokeMethod(&window, "showPage", Q_ARG(int, 0));
            window.show();
            window.raise();
            window.activateWindow();
            QApplication::setActiveWindow(&window);
            QCoreApplication::processEvents();

            AlarmPageWidget *page = window.homePage()->alarmPage();
            const auto grabRing = [&](const QString &suffix,
                                      const QVector<AlarmRingItem> &items, bool soundOn) {
                AlarmRing visual;
                visual.pageId = QStringLiteral("page-1");
                visual.pageName = QStringLiteral("日常");
                visual.items = items;
                visual.startedAt = QDateTime::currentDateTime();
                visual.deadline = visual.startedAt.addSecs(10);
                visual.soundName = QStringLiteral("音效二");
                visual.soundEnabled = soundOn;
                page->setRinging(visual);
                QCoreApplication::processEvents();
                QCoreApplication::processEvents();
                const QString theme = Theme::isDark() ? QStringLiteral("-dark") : QString();
                window.grab().save(QDir(pngDir).filePath(
                    QStringLiteral("alarms-06-ring-%1%2.png").arg(suffix, theme)));
            };
            const auto item = [](const QString &id, const QString &label, int hour, int minute) {
                AlarmRingItem value;
                value.alarmId = id;
                value.label = label;
                value.dueDate = QDate::currentDate();
                value.dueTime = QTime(hour, minute);
                return value;
            };
            grabRing(QStringLiteral("1"), {item(QStringLiteral("a1"), QStringLiteral("起床"),
                                                7, 0)},
                     true);
            grabRing(QStringLiteral("n"),
                     {item(QStringLiteral("a1"), QStringLiteral("起床"), 7, 0),
                      item(QStringLiteral("a2"), QStringLiteral("开会"), 7, 0),
                      item(QStringLiteral("a3"), QStringLiteral("吃药"), 7, 1)},
                     true);
            grabRing(QStringLiteral("sound-off"),
                     {item(QStringLiteral("a1"), QStringLiteral("起床"), 7, 0)}, false);
            page->setRinging(AlarmRing{});
            lines << QStringLiteral("screenshots_dir=%1").arg(pngDir);
        }

        // 真实闹钟页：卡片只在闹钟模式页；切到番茄钟 / 计时器再回来，10 秒内仍看到剩余。
        if (window.homePage() != nullptr && window.homePage()->alarmPage() != nullptr) {
            AlarmPageWidget *realPage = window.homePage()->alarmPage();
            auto *card = realPage->findChild<QFrame *>(QStringLiteral("alarmRingCard"));
            auto *progress = realPage->findChild<QProgressBar *>(QStringLiteral("alarmRingProgress"));

            AlarmRing pageRing;
            pageRing.pageId = QStringLiteral("page-1");
            pageRing.pageName = QStringLiteral("日常");
            AlarmRingItem pageItem;
            pageItem.alarmId = QStringLiteral("a1");
            pageItem.label = QStringLiteral("起床");
            pageItem.dueDate = QDate::currentDate();
            pageItem.dueTime = QTime(7, 0);
            pageRing.items = {pageItem};
            pageRing.startedAt = QDateTime::currentDateTime();
            pageRing.deadline = pageRing.startedAt.addSecs(10);
            pageRing.soundName = QStringLiteral("音效一");
            pageRing.soundEnabled = true;

            window.homePage()->setMode(HomeMode::Alarm);
            QMetaObject::invokeMethod(&window, "showPage", Q_ARG(int, 0));
            QCoreApplication::processEvents();
            realPage->setRinging(pageRing);
            QCoreApplication::processEvents();
            lines << QStringLiteral("real_page_alarm_mode_card=%1 remaining_gt0=%2")
                         .arg(card != nullptr && card->isVisible() ? 1 : 0)
                         .arg(progress != nullptr && progress->value() > 0 ? 1 : 0);

            window.homePage()->setMode(HomeMode::Pomodoro);
            QCoreApplication::processEvents();
            lines << QStringLiteral("real_page_pomodoro_card_hidden=%1")
                         .arg(card == nullptr || !card->isVisible() ? 1 : 0);

            window.homePage()->setMode(HomeMode::Alarm);
            QCoreApplication::processEvents();
            QCoreApplication::processEvents();
            lines << QStringLiteral("real_page_back_card=%1 remaining_gt0=%2")
                         .arg(card != nullptr && card->isVisible() ? 1 : 0)
                         .arg(progress != nullptr && progress->value() > 0 ? 1 : 0);

            realPage->setRinging(AlarmRing{});
            QCoreApplication::processEvents();
            lines << QStringLiteral("real_page_idle_card_hidden=%1")
                         .arg(card == nullptr || !card->isVisible() ? 1 : 0);
        }

        lines << QStringLiteral("resolved=%1 lastFired_writes=%2")
                     .arg(resolved.size())
                     .arg(marks);
        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-geometry <报告>：量真实闹钟页的版式数值（不是原型截图）。
    // 三点式 48×16、页签行 35、行 62、时间 27px / 标签 11px / 错误 10px、
    // 页总开关 34×20、响铃卡与 3px 进度条、空页 / 全空文案、页设置 380 / 编辑 420；
    // 800×600 与 960×620 各验一次不裁切；8 页页签横滚、20 行列表滚动。
    const int alarmGeometryArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-alarm-geometry")));
    if (alarmGeometryArg >= 0 && alarmGeometryArg + 1 < args.size() && context != nullptr
        && context->alarms != nullptr && window.homePage() != nullptr
        && window.homePage()->alarmPage() != nullptr) {
        const QString report = args.at(alarmGeometryArg + 1);
        QString pngDir;
        if (alarmGeometryArg + 2 < args.size() && !args.at(alarmGeometryArg + 2).startsWith('-')) {
            pngDir = args.at(alarmGeometryArg + 2);
        }
        QStringList lines;
        AlarmRepository &repository = *context->alarms;
        AlarmPageWidget *page = window.homePage()->alarmPage();
        HomePage *home = window.homePage();
        const QString originalPath = context->alarmsPath;
        QTemporaryDir dir;
        context->alarmsPath = dir.filePath(QStringLiteral("alarms.json"));
        repository.reload();

        const auto settle = []() { QCoreApplication::processEvents(); };
        if (!pngDir.isEmpty()) {
            QDir().mkpath(pngDir);
        }
        const QString themeSuffix =
            Theme::isDark() ? QStringLiteral("-dark") : QString();
        const auto captureBoth = [&](const QString &name) {
            if (pngDir.isEmpty()) {
                return;
            }
            for (const QSize size : {QSize(800, 600), QSize(960, 620)}) {
                window.resize(size);
                settle();
                settle();
                window.grab().save(QDir(pngDir).filePath(QStringLiteral("alarms-10-%1-%2%3.png")
                                                             .arg(name)
                                                             .arg(size.width())
                                                             .arg(themeSuffix)));
            }
            window.resize(800, 600);
            settle();
        };
        const auto captureWidget = [&](QWidget *widget, const QString &name) {
            if (pngDir.isEmpty() || widget == nullptr) {
                return;
            }
            widget->grab().save(
                QDir(pngDir).filePath(QStringLiteral("alarms-10-%1%2.png").arg(name, themeSuffix)));
        };
        const auto showAlarmPage = [&]() {
            home->setMode(HomeMode::Alarm);
            QMetaObject::invokeMethod(&window, "showPage", Q_ARG(int, 0));
            settle();
            page->reload();
            settle();
            settle();
        };
        const auto sizeText = [](const QWidget *widget) {
            return widget != nullptr
                       ? QStringLiteral("%1x%2").arg(widget->width()).arg(widget->height())
                       : QStringLiteral("none");
        };
        const auto labelText = [&](const char *name) {
            auto *label = page->findChild<QLabel *>(QString::fromLatin1(name));
            return label != nullptr ? label->text() : QStringLiteral("<missing>");
        };
        const auto buttonText = [&](const char *name) {
            auto *button = page->findChild<QPushButton *>(QString::fromLatin1(name));
            return button != nullptr ? button->text() : QStringLiteral("<missing>");
        };
        const auto widgetVisible = [](const QWidget *widget) {
            return widget != nullptr && widget->isVisible();
        };

        window.resize(800, 600);
        window.show();
        window.raise();
        window.activateWindow();
        QApplication::setActiveWindow(&window);
        settle();

        const QString pageA = repository.snapshot().selectedPageId;
        repository.renamePage(pageA, QStringLiteral("日常"));
        const QString pageB = repository.addPage(QStringLiteral("休闲")).id;
        repository.addPage(QStringLiteral("临时"));
        repository.setSelectedPage(pageA);
        showAlarmPage();

        // ---- 计时器 → 闹钟（隐藏态先记脏，再在 showEvent 里补渲染）----
        // 回归：`render()` 曾在 showEvent 里冻住视口并抽干 LayoutRequest，
        // 页面还没可见时布局激活被跳过，请求又不再补发，滚动内容停在旧尺寸，
        // 页签以下整块留着计时器页的像素。判据是滚动内容至少铺满视口。
        {
            home->setMode(HomeMode::Timer);
            settle();
            page->reload(); // 隐藏态只记脏
            home->setMode(HomeMode::Alarm);
            settle();
            settle();
            auto *contentScroll =
                page->findChild<QScrollArea *>(QStringLiteral("alarmContentScroll"));
            const QWidget *viewport = contentScroll != nullptr ? contentScroll->viewport() : nullptr;
            const QWidget *content = contentScroll != nullptr ? contentScroll->widget() : nullptr;
            const bool covers = viewport != nullptr && content != nullptr
                                && content->width() >= viewport->width()
                                && content->height() >= viewport->height();
            lines << QStringLiteral("mode_switch_content_covers=%1 content=%2 viewport=%3")
                         .arg(covers ? 1 : 0)
                         .arg(sizeText(content), sizeText(viewport));
        }

        // ---- 三点式 / 页签行 / 页总开关 / 全空文案 ----
        auto *modeControl = home->findChild<QWidget *>(QStringLiteral("homeModeControl"));
        auto *tabsRow = page->findChild<QWidget *>(QStringLiteral("alarmTabsRow"));
        auto *tabsScroll = page->findChild<QScrollArea *>(QStringLiteral("alarmTabsScroll"));
        auto *pageSwitch = page->findChild<QWidget *>(QStringLiteral("alarmPageEnabledSwitch"));
        lines << QStringLiteral("mode_control=%1 dots=3 dot_area=16x16")
                     .arg(sizeText(modeControl));
        lines << QStringLiteral("tabs_row_h=%1 tabs_scroll_h=%2 page_switch=%3")
                     .arg(tabsRow != nullptr ? tabsRow->height() : -1)
                     .arg(tabsScroll != nullptr ? tabsScroll->height() : -1)
                     .arg(sizeText(pageSwitch));
        auto *moreButton = page->findChild<QWidget *>(QStringLiteral("alarmPageMore"));
        auto *enabledLabel = page->findChild<QWidget *>(
            QStringLiteral("alarmPageEnabledLabel"));
        const bool moreLeftOfLabel =
            moreButton != nullptr && enabledLabel != nullptr && pageSwitch != nullptr
            && moreButton->x() < enabledLabel->x() && enabledLabel->x() < pageSwitch->x();
        lines << QStringLiteral("page_controls_more_left=%1 x=%2/%3/%4")
                     .arg(moreLeftOfLabel ? 1 : 0)
                     .arg(moreButton != nullptr ? moreButton->x() : -1)
                     .arg(enabledLabel != nullptr ? enabledLabel->x() : -1)
                     .arg(pageSwitch != nullptr ? pageSwitch->x() : -1);
        lines << QStringLiteral("all_empty_title=%1")
                     .arg(labelText("alarmEmptyTitle"));
        captureBoth(QStringLiteral("empty-all"));

        // ---- 行：62px、时间 27px、标签 11px、错误 10px ----
        repository.addAlarm(pageA, QStringLiteral("07:00"), QStringLiteral("起床"),
                            QStringLiteral("音效一"));
        repository.addAlarm(pageA, QStringLiteral("08:30"), QStringLiteral("吃药"),
                            QStringLiteral("音效二"));
        showAlarmPage();
        const QList<QWidget *> rows = page->findChildren<QWidget *>(QStringLiteral("alarmRow"));
        auto *timeLabel = page->findChild<QLabel *>(QStringLiteral("alarmRowTime"));
        auto *rowLabel = page->findChild<QLabel *>(QStringLiteral("alarmRowLabel"));
        auto *rowSub = page->findChild<QLabel *>(QStringLiteral("alarmRowSub"));
        auto *rowSwitch = page->findChild<QWidget *>(QStringLiteral("alarmRowEnabled"));
        lines << QStringLiteral("row_h=%1 row_count=%2 time_w=%3 time_px=%4 label_px=%5 sub_px=%6 "
                                "row_switch=%7")
                     .arg(rows.isEmpty() ? -1 : rows.first()->height())
                     .arg(rows.size())
                     .arg(timeLabel != nullptr ? timeLabel->width() : -1)
                     .arg(timeLabel != nullptr ? timeLabel->font().pixelSize() : -1)
                     .arg(rowLabel != nullptr ? rowLabel->font().pixelSize() : -1)
                     .arg(rowSub != nullptr ? rowSub->font().pixelSize() : -1)
                     .arg(sizeText(rowSwitch));
        auto *column = page->findChild<QWidget *>(QStringLiteral("alarmColumn"));
        lines << QStringLiteral("content_column=%1 page_title=%2 page_sub=%3")
                     .arg(sizeText(column), labelText("alarmPageTitle"),
                          labelText("alarmPageSub"));
        captureBoth(QStringLiteral("list"));

        // ---- 页总开关关：横幅文案 + 行仍可见、单条开关仍可用 ----
        repository.setPageEnabled(pageA, false);
        showAlarmPage();
        auto *offHint = page->findChild<QWidget *>(QStringLiteral("alarmOffHint"));
        const QList<QWidget *> offRows =
            page->findChildren<QWidget *>(QStringLiteral("alarmRow"));
        lines << QStringLiteral("page_off_hint=%1 off_hint_visible=%2 off_rows=%3")
                     .arg(labelText("alarmOffHintLabel"))
                     .arg(widgetVisible(offHint) ? 1 : 0)
                     .arg(offRows.size());
        captureBoth(QStringLiteral("page-off"));
        repository.setPageEnabled(pageA, true);
        showAlarmPage();

        // ---- 空页（非全空）：说明与「添加第一个闹钟」 ----
        repository.setSelectedPage(pageB);
        showAlarmPage();
        lines << QStringLiteral("empty_page_title=%1 empty_add=%2")
                     .arg(labelText("alarmEmptyTitle"), buttonText("alarmEmptyAdd"));
        captureBoth(QStringLiteral("empty-page"));
        repository.setSelectedPage(pageA);
        showAlarmPage();

        // ---- 响铃卡：标题 / 条目 / 3px 进度 / 提示音关 ----
        auto *ringCard = page->findChild<QWidget *>(QStringLiteral("alarmRingCard"));
        auto *ringProgress = page->findChild<QWidget *>(QStringLiteral("alarmRingProgress"));
        auto *ringTitle = page->findChild<QLabel *>(QStringLiteral("alarmRingTitle"));
        auto *ringSoundOff = page->findChild<QLabel *>(QStringLiteral("alarmRingSoundOff"));
        AlarmRing ring;
        ring.pageId = pageA;
        ring.pageName = QStringLiteral("日常");
        AlarmRingItem firstItem;
        firstItem.alarmId = QStringLiteral("a1");
        firstItem.label = QStringLiteral("起床");
        firstItem.dueDate = QDate::currentDate();
        firstItem.dueTime = QTime(7, 0);
        ring.items.append(firstItem);
        ring.startedAt = QDateTime::currentDateTime();
        ring.deadline = ring.startedAt.addSecs(10);
        ring.soundName = QStringLiteral("音效一");
        ring.soundEnabled = true;
        page->setRinging(ring);
        settle();
        settle();
        captureBoth(QStringLiteral("ring-1"));
        AlarmRingItem secondItem = firstItem;
        secondItem.alarmId = QStringLiteral("a2");
        secondItem.label = QStringLiteral("吃药");
        secondItem.dueTime = QTime(8, 30);
        ring.items.append(secondItem);
        ring.deadline = ring.startedAt.addSecs(10); // 合并不延长
        page->setRinging(ring);
        settle();
        settle();
        lines << QStringLiteral("ring_card=%1 ring_progress_h=%2 ring_items=%3 ring_title=%4")
                     .arg(sizeText(ringCard))
                     .arg(ringProgress != nullptr ? ringProgress->height() : -1)
                     .arg(page->findChildren<QLabel *>(QStringLiteral("alarmRingItem")).size())
                     .arg(ringTitle != nullptr ? ringTitle->text() : QStringLiteral("<missing>"));
        captureBoth(QStringLiteral("ring-n"));
        ring.soundEnabled = false;
        page->setRinging(ring);
        settle();
        lines << QStringLiteral("ring_sound_off_visible=%1 ring_sound_off=%2")
                     .arg(widgetVisible(ringSoundOff) ? 1 : 0)
                     .arg(ringSoundOff != nullptr ? ringSoundOff->text() : QStringLiteral("<missing>"));
        captureBoth(QStringLiteral("ring-sound-off"));
        page->setRinging(AlarmRing{});
        settle();

        // ---- 两扇对话框：编辑 420 / 页设置 380 ----
        {
            AlarmEditDialog edit(nullptr);
            edit.show();
            settle();
            auto *picker = edit.findChild<QWidget *>(QStringLiteral("alarmTimeWheel"));
            auto *hourWheel = static_cast<TimeWheel *>(
                edit.findChild<QWidget *>(QStringLiteral("alarmHourWheel")));
            auto *minuteWheel = static_cast<TimeWheel *>(
                edit.findChild<QWidget *>(QStringLiteral("alarmMinuteWheel")));
            lines << QStringLiteral("edit_dialog=%1 wheel=%2 wheel_count=%3 sound_button=%4 "
                                    "fixed=%5..%6 hint=%7")
                         .arg(sizeText(&edit))
                         .arg(picker != nullptr ? sizeText(picker) : QStringLiteral("none"))
                         .arg(edit.findChildren<QWidget *>(
                                      QStringLiteral("alarmHourWheel")).size()
                              + edit.findChildren<QWidget *>(
                                        QStringLiteral("alarmMinuteWheel")).size())
                         .arg(edit.findChildren<QPushButton *>(
                                  QStringLiteral("alarmSoundValue")).size())
                         .arg(edit.minimumWidth())
                         .arg(edit.maximumWidth())
                         .arg(edit.sizeHint().width());
            const int initialHour = hourWheel != nullptr ? hourWheel->value() : -1;
            const int initialMinute = minuteWheel != nullptr ? minuteWheel->value() : -1;
            lines << QStringLiteral("edit_initial=%1:%2 initial_ok=%3")
                         .arg(initialHour, 2, 10, QLatin1Char('0'))
                         .arg(initialMinute, 2, 10, QLatin1Char('0'))
                         .arg(initialHour == 0 && initialMinute == 0 ? 1 : 0);
            // 按住上下数字 500ms：至少要走 2 格（350ms 后每 55ms 一格）。
            if (hourWheel != nullptr) {
                hourWheel->setValue(10);
                const int before = hourWheel->value();
                const QPointF local(hourWheel->width() / 2.0, 8);
                const QPointF global(hourWheel->mapToGlobal(local.toPoint()));
                QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton,
                                  Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(hourWheel, &press);
                QElapsedTimer timer;
                timer.start();
                while (timer.elapsed() < 500) {
                    QCoreApplication::processEvents();
                }
                QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton,
                                    Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(hourWheel, &release);
                const int steps = before - hourWheel->value();
                lines << QStringLiteral("wheel_hold_steps=%1 ok=%2")
                             .arg(steps)
                             .arg(steps >= 2 ? 1 : 0);
            }
            // 键盘方向键按住走同一条匀速：不能再用系统 key repeat 的节奏。
            if (hourWheel != nullptr) {
                hourWheel->setFocus();
                hourWheel->setValue(10, false);
                const int before = hourWheel->value();
                QKeyEvent keyPress(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
                QApplication::sendEvent(hourWheel, &keyPress);
                QElapsedTimer keyTimer;
                keyTimer.start();
                while (keyTimer.elapsed() < 500) {
                    QCoreApplication::processEvents();
                }
                QKeyEvent keyRelease(QEvent::KeyRelease, Qt::Key_Up, Qt::NoModifier);
                QApplication::sendEvent(hourWheel, &keyRelease);
                const int steps = before - hourWheel->value();
                lines << QStringLiteral("wheel_key_hold_steps=%1 ok=%2")
                             .arg(steps)
                             .arg(steps >= 2 ? 1 : 0);
            }
            // 时 / 分要按 23→0、59→00 循环（不只是到顶停住）。
            const auto wraps = [](TimeWheel *wheel, int top) {
                if (wheel == nullptr) {
                    return false;
                }
                wheel->setValue(top);
                wheel->step(1);
                const bool topToZero = wheel->value() == 0;
                wheel->setValue(0);
                wheel->step(-1);
                return topToZero && wheel->value() == top;
            };
            lines << QStringLiteral("time_wrap=hour:%1 minute:%2")
                         .arg(wraps(hourWheel, 23) ? 1 : 0)
                         .arg(wraps(minuteWheel, 59) ? 1 : 0);
            if (!pngDir.isEmpty() && hourWheel != nullptr) {
                // 抓一帧滚动中间态：7 → 8 的 OutCubic 动画，50ms 时两行都还在框里。
                hourWheel->setValue(7, false);
                hourWheel->step(1);
                QElapsedTimer scrollTimer;
                scrollTimer.start();
                while (scrollTimer.elapsed() < 50) {
                    QCoreApplication::processEvents();
                }
                captureWidget(&edit, QStringLiteral("dialog-edit-scroll"));
                while (scrollTimer.elapsed() < 360) {
                    QCoreApplication::processEvents();
                }
            }
            captureWidget(&edit, QStringLiteral("dialog-edit"));
            edit.close();
        }
        {
            PageSettingsDialog pageDialog(QStringLiteral("日常"), 3, true, true);
            pageDialog.show();
            settle();
            lines << QStringLiteral("page_settings_dialog=%1").arg(sizeText(&pageDialog));
            captureWidget(&pageDialog, QStringLiteral("dialog-page-settings"));
            pageDialog.close();
        }

        // ---- 8 页：页签横滚、+ 禁用；每页长名确保真的溢出 ----
        int pageIndex = 0;
        for (const AlarmPage &existing : repository.snapshot().pages) {
            repository.renamePage(existing.id,
                                  QStringLiteral("页签溢出测试%1").arg(++pageIndex));
        }
        while (repository.snapshot().pages.size() < kMaxAlarmPages) {
            const AlarmMutationResult added =
                repository.addPage(defaultNewPageName(repository.snapshot()));
            if (!added.success) {
                break;
            }
            repository.renamePage(added.id,
                                  QStringLiteral("页签溢出测试%1").arg(++pageIndex));
        }
        repository.setSelectedPage(pageA);
        window.resize(800, 600);
        showAlarmPage();
        auto *addPageButton = page->findChild<QPushButton *>(QStringLiteral("alarmPageAdd"));
        lines << QStringLiteral("pages=%1 tabs_overflow=%2 add_page_enabled=%3 tooltip=%4")
                     .arg(repository.snapshot().pages.size())
                     .arg(tabsScroll != nullptr && tabsScroll->horizontalScrollBar() != nullptr
                                  && tabsScroll->horizontalScrollBar()->maximum() > 0
                              ? 1
                              : 0)
                     .arg(addPageButton != nullptr && addPageButton->isEnabled() ? 1 : 0)
                     .arg(addPageButton != nullptr ? addPageButton->toolTip() : QString());
        captureBoth(QStringLiteral("pages-8"));

        // ---- 20 行：列表滚动、「添加闹钟」禁用 ----
        while (true) {
            const AlarmPage *current = repository.snapshot().page(pageA);
            if (current == nullptr || current->alarms.size() >= kMaxAlarmsPerPage) {
                break;
            }
            const AlarmMutationResult added = repository.addAlarm(
                pageA, QStringLiteral("09:%1").arg(current->alarms.size(), 2, 10, QLatin1Char('0')),
                QStringLiteral("上限 %1").arg(current->alarms.size()), QStringLiteral("音效一"));
            if (!added.success) {
                break;
            }
        }
        showAlarmPage();
        auto *contentScroll = page->findChild<QScrollArea *>(QStringLiteral("alarmContentScroll"));
        auto *addAlarmRow = page->findChild<QPushButton *>(QStringLiteral("alarmAddRow"));
        lines << QStringLiteral("rows_20=%1 scroll_max=%2 add_alarm_enabled=%3 tooltip=%4")
                     .arg(page->findChildren<QWidget *>(QStringLiteral("alarmRow")).size())
                     .arg(contentScroll != nullptr && contentScroll->verticalScrollBar() != nullptr
                                  ? contentScroll->verticalScrollBar()->maximum()
                                  : -1)
                     .arg(addAlarmRow != nullptr && addAlarmRow->isEnabled() ? 1 : 0)
                     .arg(addAlarmRow != nullptr ? addAlarmRow->toolTip() : QString());
        captureBoth(QStringLiteral("many-20"));

        // ---- 800×600 / 960×620：三点式与页签行都在页内，不裁切 ----
        const auto layoutCheck = [&](int width, int height) {
            window.resize(width, height);
            settle();
            settle();
            const bool modeIn = home->rect().contains(modeControl != nullptr
                                                          ? modeControl->geometry()
                                                          : QRect());
            const bool tabsIn = page->rect().contains(tabsRow != nullptr ? tabsRow->geometry()
                                                                         : QRect());
            const bool switchIn = tabsRow != nullptr
                                  && tabsRow->rect().contains(pageSwitch != nullptr
                                                                  ? pageSwitch->geometry()
                                                                  : QRect());
            lines << QStringLiteral("layout_%1x%2=ok mode_in_page=%3 tabs_in_page=%4 "
                                    "switch_in_tabs=%5")
                         .arg(width)
                         .arg(height)
                         .arg(modeIn ? 1 : 0)
                         .arg(tabsIn ? 1 : 0)
                         .arg(switchIn ? 1 : 0);
        };
        layoutCheck(800, 600);
        layoutCheck(960, 620);

        context->alarmsPath = originalPath;
        repository.reload();
        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    // --debug-alarm-clock-gate <报告> [秒]：量闹钟两只表。
    // 无活跃 → 0 唤醒；有活跃粗拍 ≈ 秒/60（±1）、窗口外细拍 0、窗口内细拍 ≈ 秒。
    const int alarmClockGateArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-alarm-clock-gate")));
    if (alarmClockGateArg >= 0 && alarmClockGateArg + 1 < args.size()) {
        const QString report = args.at(alarmClockGateArg + 1);
        int seconds = 65;
        if (alarmClockGateArg + 2 < args.size()
            && !args.at(alarmClockGateArg + 2).startsWith(QLatin1String("--"))) {
            seconds = qMax(1, args.at(alarmClockGateArg + 2).toInt());
        }
        const int noActiveSeconds = qMin(seconds, 10);
        QStringList lines;
        lines << QStringLiteral("seconds=%1 noActiveSeconds=%2").arg(seconds).arg(noActiveSeconds);

        AlarmsSnapshot snapshot =
            tickSnapshot(QStringLiteral("page-1"), false,
                         {tickAlarm(QStringLiteral("a1"), QStringLiteral("07:00"))});
        AlarmScheduler scheduler([&snapshot]() { return snapshot; }, {});
        const auto waitFor = [](int milliseconds) {
            QEventLoop loop;
            QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
            loop.exec();
        };

        scheduler.start();
        waitFor(noActiveSeconds * 1000);
        lines << QStringLiteral("noActive seconds=%1 wakeups=%2 coarse=%3 fine=%4 "
                                "coarseRunning=%5 fineRunning=%6")
                     .arg(noActiveSeconds)
                     .arg(scheduler.coarseWakeups() + scheduler.fineWakeups())
                     .arg(scheduler.coarseWakeups())
                     .arg(scheduler.fineWakeups())
                     .arg(scheduler.coarseRunning() ? 1 : 0)
                     .arg(scheduler.fineRunning() ? 1 : 0);

        // 窗口外：60 分钟后的一条，细表不应启动。
        const QDateTime farNow = QDateTime::currentDateTime();
        snapshot = tickSnapshot(
            QStringLiteral("page-1"), true,
            {tickAlarm(QStringLiteral("far"), farNow.addSecs(3600).time().toString(
                                                  QStringLiteral("HH:mm")))});
        scheduler.snapshotChanged();
        int baseCoarse = scheduler.coarseWakeups();
        int baseFine = scheduler.fineWakeups();
        waitFor(seconds * 1000 + 250);
        lines << QStringLiteral("activeFar seconds=%1 coarseWakeups=%2 fineWakeups=%3 "
                                "coarseRunning=%4 fineRunning=%5")
                     .arg(seconds)
                     .arg(scheduler.coarseWakeups() - baseCoarse)
                     .arg(scheduler.fineWakeups() - baseFine)
                     .arg(scheduler.coarseRunning() ? 1 : 0)
                     .arg(scheduler.fineRunning() ? 1 : 0);

        // 窗口内：约 90 秒后的一条（due - 2min 已包含现在），细表应走满这一段。
        const QDateTime nearNow = QDateTime::currentDateTime();
        snapshot = tickSnapshot(
            QStringLiteral("page-1"), true,
            {tickAlarm(QStringLiteral("near"), nearNow.addSecs(90).time().toString(
                                                   QStringLiteral("HH:mm")))});
        scheduler.snapshotChanged();
        baseCoarse = scheduler.coarseWakeups();
        baseFine = scheduler.fineWakeups();
        waitFor(seconds * 1000 + 250);
        lines << QStringLiteral("activeNear seconds=%1 coarseWakeups=%2 fineWakeups=%3 "
                                "coarseRunning=%4 fineRunning=%5")
                     .arg(seconds)
                     .arg(scheduler.coarseWakeups() - baseCoarse)
                     .arg(scheduler.fineWakeups() - baseFine)
                     .arg(scheduler.coarseRunning() ? 1 : 0)
                     .arg(scheduler.fineRunning() ? 1 : 0);
        scheduler.stop();

        writeProbeReport(report, lines);
        for (const QString &line : lines) {
            std::fprintf(stdout, "%s\n", line.toUtf8().constData());
        }
        std::fflush(stdout);
        return 0;
    }

    return -1;
}

} // namespace probes
} // namespace jiwei
