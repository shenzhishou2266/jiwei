#include "probes/ProbeLifecycle.h"

#include "MainWindow.h"
#include "data/Settings.h"
#include "lifecycle/Autostart.h"
#include "lifecycle/AutostartContract.h"
#include "lifecycle/ClosePolicy.h"
#include "lifecycle/SingleInstance.h"
#include "lifecycle/SingleInstanceArgs.h"
#include "pages/SettingsPage.h"
#include "probes/ProbeArgs.h"
#include "probes/ProbeReport.h"
#include "probes/RunContext.h"
#include "update/UpdateChecker.h"
#include "update/UpdatePolicy.h"
#include "update/UpdateService.h"
#include "update/UpdateSources.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTimer>
#include <QUrl>

namespace jiwei::probes
{

namespace
{
QString boolText(bool value)
{
    return value ? QStringLiteral("1") : QStringLiteral("0");
}

QString stateText(update::UpdateState state)
{
    return update::updateStateName(state);
}

QString closePolicyReport(MainWindow &window)
{
    QStringList lines;
    lines << QStringLiteral("closeBehavior=%1")
                 .arg(closeBehaviorToString(Settings::instance().current().closeBehavior));
    lines << QStringLiteral("trayCreated=%1").arg(boolText(window.hasTray()));
    lines << QStringLiteral("mainVisible=%1").arg(boolText(window.isVisible()));
    lines << QStringLiteral("isMinimized=%1").arg(boolText(window.isMinimized()));
    lines << QStringLiteral("autostartSession=%1").arg(boolText(window.autostartSession()));
    lines << QStringLiteral("trayHintShown=%1")
                 .arg(boolText(Settings::instance().current().trayHintShown));
    return lines.join(QLatin1Char('\n'));
}
} // namespace

int runLifecycleProbes(RunContext &ctx)
{
    MainWindow &window = ctx.window;
    const ProbeArgs &probeArgs = ctx.probeArgs;
    const QStringList &args = ctx.args;

    // --debug-update-check <report> [manifestPath|url]：用本地清单检查，不下载、不写 settings。
    const int updateCheckArg = int(probeArgs.indexOf(QStringLiteral("--debug-update-check")));
    if (updateCheckArg >= 0 && updateCheckArg + 1 < args.size()) {
        const QString report = args.at(updateCheckArg + 1);
        QString source;
        if (updateCheckArg + 2 < args.size() && !args.at(updateCheckArg + 2).startsWith(QLatin1String("--"))) {
            source = args.at(updateCheckArg + 2);
        }
        QElapsedTimer timer;
        timer.start();
        update::UpdateCheckResult result;
        if (source.startsWith(QStringLiteral("http://")) || source.startsWith(QStringLiteral("https://"))) {
            update::UpdateChecker checker;
            checker.setManifestUrl(QUrl(source));
            checker.setUserAgent(QStringLiteral("jiwei/%1")
                                     .arg(QCoreApplication::applicationVersion()));
            QEventLoop loop;
            QTimer timeout;
            timeout.setSingleShot(true);
            timeout.setInterval(20000);
            QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
            QObject::connect(&checker, &update::UpdateChecker::finished, &loop,
                             [&result, &loop](const update::UpdateCheckResult &value) {
                                 result = value;
                                 loop.quit();
                             });
            timeout.start();
            checker.check();
            loop.exec();
        } else {
            QFile file(source);
            if (!file.open(QIODevice::ReadOnly)) {
                result.kind = update::UpdateCheckResult::Kind::Failure;
                result.error = QStringLiteral("无法读取本地清单");
            } else {
                update::UpdateManifest manifest;
                QString error;
                const auto parseResult = update::parseUpdateManifest(file.readAll(), manifest, &error);
                if (parseResult == update::ManifestParseError::None) {
                    result.kind = update::UpdateCheckResult::Kind::Success;
                    result.manifest = manifest;
                } else {
                    result.kind = update::UpdateCheckResult::Kind::Failure;
                    result.error = update::manifestErrorText(parseResult);
                }
            }
        }

        update::UpdatePolicy policy(QCoreApplication::applicationVersion());
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        switch (result.kind) {
        case update::UpdateCheckResult::Kind::Success:
            policy.succeed(result.manifest, now);
            break;
        case update::UpdateCheckResult::Kind::NoRelease:
            policy.noRelease(now);
            break;
        case update::UpdateCheckResult::Kind::Failure:
            policy.fail(result.error, now);
            break;
        }

        QStringList lines;
        lines << QStringLiteral("currentVersion=%1").arg(QCoreApplication::applicationVersion());
        lines << QStringLiteral("manifestSource=%1").arg(source);
        lines << QStringLiteral("remoteVersion=%1").arg(result.manifest.version);
        lines << QStringLiteral("state=%1").arg(stateText(policy.status().state));
        lines << QStringLiteral("pageUrl=%1").arg(update::kReleasesPageUrl);
        lines << QStringLiteral("notesBytes=%1").arg(result.manifest.notes.toUtf8().size());
        lines << QStringLiteral("revoked=%1").arg(boolText(result.manifest.revoked));
        lines << QStringLiteral("httpStatus=%1").arg(result.httpStatus);
        lines << QStringLiteral("elapsedMs=%1").arg(timer.elapsed());
        lines << QStringLiteral("error=%1").arg(result.error);
        writeProbeReport(report, lines);
        return 0;
    }

    // --debug-update-state <report>：只读 dump，不联网、不写 settings。
    const int updateStateArg = int(probeArgs.indexOf(QStringLiteral("--debug-update-state")));
    if (updateStateArg >= 0 && updateStateArg + 1 < args.size()) {
        const QString report = args.at(updateStateArg + 1);
        const AppSettings &settings = Settings::instance().current();
        const update::UpdateStatus &status =
            window.updateService() != nullptr ? window.updateService()->status()
                                              : update::UpdateStatus{};
        QStringList lines;
        lines << QStringLiteral("autoCheckUpdates=%1").arg(boolText(settings.autoCheckUpdates));
        lines << QStringLiteral("lastAttemptAt=%1").arg(settings.lastUpdateAttemptAt);
        lines << QStringLiteral("lastSuccessAt=%1").arg(settings.lastUpdateSuccessAt);
        lines << QStringLiteral("skippedVersion=%1")
                     .arg(Settings::instance().skippedUpdateVersion());
        lines << QStringLiteral("state=%1").arg(stateText(status.state));
        lines << QStringLiteral("remoteVersion=%1").arg(status.version);
        lines << QStringLiteral("hasRedDot=%1")
                     .arg(boolText(window.updateService() != nullptr
                                   && window.updateService()->hasRedDot()));
        lines << QStringLiteral("pageUrl=%1").arg(update::kReleasesPageUrl);
        writeProbeReport(report, lines);
        return 0;
    }

    // --debug-about-state <idle|checking|latest|available|skipped|revoked|norelease|failed>
    const int aboutStateArg = int(probeArgs.indexOf(QStringLiteral("--debug-about-state")));
    if (aboutStateArg >= 0 && aboutStateArg + 1 < args.size()) {
        if (window.settingsPage() != nullptr) {
            window.settingsPage()->debugAboutState(args.at(aboutStateArg + 1));
        }
        return -1; // 留给 --grab-page 截图
    }

    // --debug-settings-nav <report>
    const int settingsNavArg = int(probeArgs.indexOf(QStringLiteral("--debug-settings-nav")));
    if (settingsNavArg >= 0 && settingsNavArg + 1 < args.size()) {
        const QString report = args.at(settingsNavArg + 1);
        if (window.settingsPage() != nullptr) {
            // 等首帧后的布局落地，几何才是用户看到的 4 等分（不是构造期的 640）。
            window.activateFromSecondInstance(QStringLiteral("settings"), false, false);
            QTimer::singleShot(600, &window, [report, &window]() {
                if (window.settingsPage() != nullptr) {
                    writeProbeReport(report, window.settingsPage()->debugNavReport());
                }
                QCoreApplication::exit(0);
            });
        }
        return -1;
    }

    // --debug-close-policy <report>
    const int closePolicyArg = int(probeArgs.indexOf(QStringLiteral("--debug-close-policy")));
    if (closePolicyArg >= 0 && closePolicyArg + 1 < args.size()) {
        writeProbeReport(args.at(closePolicyArg + 1),
                         closePolicyReport(window).split(QLatin1Char('\n')));
        return 0;
    }

    // --debug-close-now <tray|exit> <report>
    const int closeNowArg = int(probeArgs.indexOf(QStringLiteral("--debug-close-now")));
    if (closeNowArg >= 0 && closeNowArg + 2 < args.size()) {
        const QString mode = args.at(closeNowArg + 1);
        const QString report = args.at(closeNowArg + 2);
        // 动作探针显式把关闭档设成要验的那一档（e2e 已隔离 APPDATA）。
        Settings::instance().setCloseBehavior(mode == QStringLiteral("exit")
                                                  ? CloseBehavior::Exit
                                                  : CloseBehavior::Tray);
        if (mode == QStringLiteral("exit")) {
            writeProbeReport(report, closePolicyReport(window).split(QLatin1Char('\n')));
            window.close();
            return 0;
        }
        window.close(); // 收托盘：hide + ignore，进程继续
        writeProbeReport(report, closePolicyReport(window).split(QLatin1Char('\n')));
        return -1; // 让事件循环继续跑；e2e 检查进程存活后再杀
    }

    // --debug-autostart <report> [valueName]
    const int autostartArg = int(probeArgs.indexOf(QStringLiteral("--debug-autostart")));
    if (autostartArg >= 0 && autostartArg + 1 < args.size()) {
        const QString report = args.at(autostartArg + 1);
        const QString valueName = (autostartArg + 2 < args.size()
                                   && !args.at(autostartArg + 2).startsWith(QLatin1String("--")))
                                      ? args.at(autostartArg + 2)
                                      : lifecycle::kAutostartValueName;
        lifecycle::Autostart autostart(valueName);
        const lifecycle::AutostartEntry entry = autostart.read();
        const bool intent = Settings::instance().current().autostartEnabled;
        const QString exe = lifecycle::Autostart::currentExePath();
        const auto status = lifecycle::reconcileAutostart(
            intent, entry.present, lifecycle::autostartCommandMatches(entry.commandLine, exe),
            lifecycle::decodeStartupApproved(entry.startupApproved));
        QStringList lines;
        lines << QStringLiteral("valueName=%1").arg(valueName);
        lines << QStringLiteral("settingEnabled=%1").arg(boolText(intent));
        lines << QStringLiteral("valuePresent=%1").arg(boolText(entry.present));
        lines << QStringLiteral("commandLine=%1").arg(entry.commandLine);
        lines << QStringLiteral("expectedCommandLine=%1")
                     .arg(lifecycle::autostartCommandLine(exe));
        lines << QStringLiteral("pathMatches=%1")
                     .arg(boolText(lifecycle::autostartCommandMatches(entry.commandLine, exe)));
        lines << QStringLiteral("status=%1")
                     .arg(int(status.status) == int(lifecycle::AutostartStatus::On) ? QStringLiteral("on")
                          : int(status.status) == int(lifecycle::AutostartStatus::Off) ? QStringLiteral("off")
                          : int(status.status) == int(lifecycle::AutostartStatus::Missing) ? QStringLiteral("missing")
                          : int(status.status) == int(lifecycle::AutostartStatus::Disabled) ? QStringLiteral("disabled")
                                                                                            : QStringLiteral("stale"));
        lines << QStringLiteral("startupApprovedHex=%1")
                     .arg(lifecycle::startupApprovedHex(entry.startupApproved));
        lines << QStringLiteral("developmentBuild=%1")
                     .arg(boolText(lifecycle::isDevelopmentBuild(exe)));
        lines << QStringLiteral("exePath=%1").arg(exe);
        writeProbeReport(report, lines);
        return 0;
    }

    // --debug-autostart-write <on|off> [valueName] [report]：e2e 专用，必须显式。
    const int autostartWriteArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-autostart-write")));
    if (autostartWriteArg >= 0 && autostartWriteArg + 1 < args.size()) {
        const QString mode = args.at(autostartWriteArg + 1);
        const QString valueName = (autostartWriteArg + 2 < args.size()
                                   && !args.at(autostartWriteArg + 2).startsWith(QLatin1String("--")))
                                      ? args.at(autostartWriteArg + 2)
                                      : QStringLiteral("jiwei-autostart-probe");
        const QString report = (autostartWriteArg + 3 < args.size()
                                && !args.at(autostartWriteArg + 3).startsWith(QLatin1String("--")))
                                   ? args.at(autostartWriteArg + 3)
                                   : QString();
        lifecycle::Autostart autostart(valueName);
        QString error;
        const bool ok = mode == QStringLiteral("on") ? autostart.writeCurrentExe(&error)
                                                     : autostart.remove(&error);
        if (!report.isEmpty()) {
            QStringList lines;
            lines << QStringLiteral("valueName=%1").arg(valueName);
            lines << QStringLiteral("mode=%1").arg(mode);
            lines << QStringLiteral("ok=%1").arg(boolText(ok));
            lines << QStringLiteral("error=%1").arg(error);
            lines << QStringLiteral("commandLine=%1").arg(autostart.read().commandLine);
            writeProbeReport(report, lines);
        }
        return ok ? 0 : 1;
    }

    // --debug-autostart-session <report>：配 --autostart 跑，断言主窗不可见、托盘存在。
    const int autostartSessionArg =
        int(probeArgs.indexOf(QStringLiteral("--debug-autostart-session")));
    if (autostartSessionArg >= 0 && autostartSessionArg + 1 < args.size()) {
        QStringList lines;
        lines << QStringLiteral("autostartSession=%1").arg(boolText(window.autostartSession()));
        lines << QStringLiteral("mainVisible=%1").arg(boolText(window.isVisible()));
        lines << QStringLiteral("trayCreated=%1").arg(boolText(window.hasTray()));
        lines << QStringLiteral("closeBehavior=%1")
                     .arg(closeBehaviorToString(Settings::instance().current().closeBehavior));
        writeProbeReport(args.at(autostartSessionArg + 1), lines);
        return 0;
    }

    // --debug-single-instance-host <report>：作为主实例，记录收到的激活消息。
    const int hostArg = int(probeArgs.indexOf(QStringLiteral("--debug-single-instance-host")));
    if (hostArg >= 0 && hostArg + 1 < args.size()) {
        const QString report = args.at(hostArg + 1);
        auto writeHost = [report](int count, const QString &lastPayload) {
            QStringList lines;
            lines << QStringLiteral("role=host");
            lines << QStringLiteral("activationCount=%1").arg(count);
            lines << QStringLiteral("lastPayload=%1").arg(lastPayload);
            lines << QStringLiteral("lockName=%1")
                         .arg(lifecycle::singleInstanceLockName(Settings::filePath()));
            writeProbeReport(report, lines);
        };
        writeHost(0, QString());
        if (auto *instance = lifecycle::SingleInstance::current()) {
            auto *count = new int(0);
            QObject::connect(instance, &lifecycle::SingleInstance::activationReceived,
                             instance, [count, writeHost](const QByteArray &payload) {
                                 ++(*count);
                                 writeHost(*count, QString::fromUtf8(payload));
                             });
        }
        return -1; // 保持主实例活着，等 e2e 发消息
    }

    // --debug-single-instance-send <args>：向已有实例交棒并退出（e2e 专用）。
    const int sendArg = int(probeArgs.indexOf(QStringLiteral("--debug-single-instance-send")));
    if (sendArg >= 0 && sendArg + 1 < args.size()) {
        QStringList forwarded;
        const QString text = args.at(sendArg + 1);
        if (text.trimmed().startsWith(QLatin1Char('{'))) {
            const QByteArray payload = text.toUtf8();
            return lifecycle::SingleInstance::sendToExisting(
                       lifecycle::singleInstanceLockName(Settings::filePath()), payload)
                       ? 0
                       : 1;
        }
        forwarded << QStringLiteral("jiwei.exe");
        forwarded << text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const QByteArray payload = lifecycle::encodeActivation(
            lifecycle::activationFromArgs(forwarded));
        return lifecycle::SingleInstance::sendToExisting(
                   lifecycle::singleInstanceLockName(Settings::filePath()), payload)
                   ? 0
                   : 1;
    }

    return -1;
}

} // namespace jiwei::probes
