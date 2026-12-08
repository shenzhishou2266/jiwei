#include "update/UpdateService.h"

#include "data/Settings.h"
#include "lifecycle/SingleInstanceArgs.h"
#include "update/UpdateChecker.h"
#include "update/UpdateSources.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QTimer>
#include <QUrl>

namespace jiwei
{

namespace
{
qint64 nowSeconds()
{
    return QDateTime::currentSecsSinceEpoch();
}
} // namespace

UpdateService::UpdateService(QObject *parent)
    : QObject(parent)
    , m_checker(new update::UpdateChecker(this))
    , m_policy(QCoreApplication::applicationVersion())
    , m_tick(new QTimer(this))
    , m_processStartSeconds(nowSeconds())
{
    if (QCoreApplication::applicationVersion().isEmpty()) {
        m_policy.setLocalVersion(QStringLiteral("0.0.0"));
    }
    m_checker->setUserAgent(QStringLiteral("jiwei/%1").arg(QCoreApplication::applicationVersion()));
    connect(m_checker, &update::UpdateChecker::finished, this, &UpdateService::onCheckFinished);
    m_tick->setInterval(60 * 1000); // 墙钟判断：休眠醒来后一次 tick 就能补上
    connect(m_tick, &QTimer::timeout, this, [this]() {
        if (m_policy.shouldCheckOnTick(nowSeconds(), m_policy.autoCheck())) {
            checkNow();
        }
    });

    reloadFromSettings();
    m_autoSchedule = !lifecycle::isProbeInvocation(QCoreApplication::arguments());
    if (m_autoSchedule) {
        scheduleStartupCheck();
        m_tick->start();
    }
}

UpdateService::~UpdateService() = default;

void UpdateService::reloadFromSettings()
{
    Settings &settings = Settings::instance();
    const AppSettings &current = settings.current();
    m_policy.restore(current.lastUpdateAttemptAt, current.lastUpdateSuccessAt,
                     settings.skippedUpdateVersion(), current.autoCheckUpdates);
    emit stateChanged();
}

void UpdateService::scheduleStartupCheck()
{
    // 30 秒晚于首帧、emoji 回退与启动预热；之后由 m_tick 按墙钟补。
    QTimer::singleShot(int(update::kStartupDelaySeconds * 1000), this, [this]() {
        if (m_policy.shouldCheckAtStartup(nowSeconds(), m_processStartSeconds,
                                          m_policy.autoCheck())) {
            checkNow();
        }
    });
}

void UpdateService::checkNow()
{
    if (m_policy.isChecking()) {
        return; // 检查中再点：忽略，不排第二个请求
    }
    const qint64 now = nowSeconds();
    Settings::instance().setLastUpdateAttemptAt(now);
    m_policy.beginCheck(now);
    emit stateChanged();
    m_checker->check();
}

void UpdateService::onCheckFinished(const update::UpdateCheckResult &result)
{
    const qint64 now = nowSeconds();
    Settings &settings = Settings::instance();
    switch (result.kind) {
    case update::UpdateCheckResult::Kind::Success:
        settings.setLastUpdateSuccessAt(now);
        m_policy.succeed(result.manifest, now);
        break;
    case update::UpdateCheckResult::Kind::NoRelease:
        // 404 也是一次成功的检查：24 小时窗口从这次算。
        settings.setLastUpdateSuccessAt(now);
        m_policy.noRelease(now);
        break;
    case update::UpdateCheckResult::Kind::Failure:
        // 失败只更新 attempt（上面 checkNow 已写）；不自动重试，旧结果保留。
        m_policy.fail(result.error, now);
        break;
    }
    emit stateChanged();
}

void UpdateService::markAboutSeen()
{
    m_policy.markAboutSeen();
    emit stateChanged();
    emit aboutSeen();
}

void UpdateService::skipCurrentVersion()
{
    m_policy.skipCurrent();
    Settings::instance().setSkippedUpdateVersion(m_policy.skippedVersion());
    emit stateChanged();
}

void UpdateService::unskip()
{
    m_policy.unskip();
    Settings::instance().setSkippedUpdateVersion(QString());
    emit stateChanged();
}

bool UpdateService::setAutoCheck(bool enabled)
{
    if (!Settings::instance().setAutoCheckUpdates(enabled)) {
        return false;
    }
    reloadFromSettings();
    if (enabled && m_autoSchedule) {
        const qint64 now = nowSeconds();
        if (m_policy.shouldCheckAtStartup(now + update::kStartupDelaySeconds, now, true)) {
            QTimer::singleShot(int(update::kStartupDelaySeconds * 1000), this,
                               [this]() { checkNow(); });
        }
    }
    return true;
}

QString UpdateService::releasePageUrl() const
{
    return update::kReleasesPageUrl;
}

bool UpdateService::openReleasePage()
{
    const QUrl url(update::kReleasesPageUrl);
    m_lastOpenedUrl = url.toString();
    if (m_urlOpener) {
        return m_urlOpener(url);
    }
    if (lifecycle::isProbeInvocation(QCoreApplication::arguments())) {
        return true; // 探针只记录 URL，不真的拉起浏览器
    }
    return QDesktopServices::openUrl(url);
}

void UpdateService::setUrlOpener(std::function<bool(const QUrl &)> opener)
{
    m_urlOpener = std::move(opener);
}

void UpdateService::setManifestUrlForDebug(const QUrl &url)
{
    m_checker->setManifestUrl(url);
}

} // namespace jiwei
