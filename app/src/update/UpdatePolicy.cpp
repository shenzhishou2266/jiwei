#include "update/UpdatePolicy.h"

#include "update/Version.h"

#include <algorithm>

namespace jiwei::update
{

QString updateStateName(UpdateState state)
{
    switch (state) {
    case UpdateState::Idle:
        return QStringLiteral("idle");
    case UpdateState::Checking:
        return QStringLiteral("checking");
    case UpdateState::UpToDate:
        return QStringLiteral("latest");
    case UpdateState::UpdateAvailable:
        return QStringLiteral("available");
    case UpdateState::Skipped:
        return QStringLiteral("skipped");
    case UpdateState::Revoked:
        return QStringLiteral("revoked");
    case UpdateState::NoRelease:
        return QStringLiteral("norelease");
    case UpdateState::Failed:
        return QStringLiteral("failed");
    }
    return QStringLiteral("idle");
}

UpdatePolicy::UpdatePolicy(const QString &localVersion)
    : m_localVersion(localVersion)
{
}

void UpdatePolicy::restore(qint64 lastAttemptAt, qint64 lastSuccessAt,
                           const QString &skippedVersion, bool autoCheck)
{
    m_lastAttemptAt = std::max<qint64>(0, lastAttemptAt);
    m_lastSuccessAt = std::max<qint64>(0, lastSuccessAt);
    m_skippedVersion = skippedVersion;
    m_autoCheck = autoCheck;

    // 外部改写跳过版本时，已经拿到的结果要跟着改状态；检查中不覆盖（请求还在飞）。
    if (m_hasKnownResult && m_status.state != UpdateState::Checking
        && (m_known.state == UpdateState::UpdateAvailable
            || m_known.state == UpdateState::Skipped)) {
        m_status = m_known;
        if (m_known.version == m_skippedVersion) {
            m_status.state = UpdateState::Skipped;
            m_redDot = false;
        } else {
            m_status.state = UpdateState::UpdateAvailable;
            m_redDot = m_known.version != m_acknowledgedVersion;
        }
    }
}

void UpdatePolicy::beginCheck(qint64 nowSeconds)
{
    m_lastAttemptAt = std::max<qint64>(0, nowSeconds);
    m_status.state = UpdateState::Checking;
    m_status.failureNote.clear();
    m_redDot = false;
}

void UpdatePolicy::succeed(const UpdateManifest &manifest, qint64 nowSeconds)
{
    m_lastAttemptAt = std::max<qint64>(0, nowSeconds);
    m_lastSuccessAt = std::max<qint64>(0, nowSeconds);
    m_status.failureNote.clear();
    deriveFromManifest(manifest, true);
}

void UpdatePolicy::noRelease(qint64 nowSeconds)
{
    // 404 是**成功的一次检查**（服务器可达、只是还没有发布），24 小时窗口从这次算。
    m_lastAttemptAt = std::max<qint64>(0, nowSeconds);
    m_lastSuccessAt = std::max<qint64>(0, nowSeconds);
    UpdateStatus status;
    status.state = UpdateState::NoRelease;
    status.hasResult = true;
    m_known = status;
    m_hasKnownResult = true;
    m_status = status;
    m_redDot = false;
}

void UpdatePolicy::fail(const QString &reason, qint64 nowSeconds)
{
    m_lastAttemptAt = std::max<qint64>(0, nowSeconds);
    if (m_hasKnownResult) {
        // 失败不清掉上一次成功的结果；若之前已知有新版，继续显示并加一句失败。
        m_status = m_known;
        m_status.failureNote = QStringLiteral("本次检查失败：%1").arg(reason);
        // 红点只由「有新版」决定，保留原来的判断。
    } else {
        UpdateStatus status;
        status.state = UpdateState::Failed;
        status.error = reason;
        status.hasResult = false;
        m_status = status;
        m_redDot = false;
    }
}

void UpdatePolicy::skipCurrent()
{
    if (m_status.state != UpdateState::UpdateAvailable || m_status.version.isEmpty()) {
        return;
    }
    m_skippedVersion = m_status.version;
    m_status.state = UpdateState::Skipped;
    m_redDot = false;
}

void UpdatePolicy::unskip()
{
    m_skippedVersion.clear();
    if (m_hasKnownResult && m_known.state == UpdateState::UpdateAvailable) {
        m_status = m_known;
        m_status.failureNote.clear();
        m_redDot = m_status.version != m_acknowledgedVersion;
    }
}

void UpdatePolicy::markAboutSeen()
{
    if (m_status.state == UpdateState::UpdateAvailable) {
        m_acknowledgedVersion = m_status.version;
    }
    m_redDot = false;
}

bool UpdatePolicy::shouldCheckAtStartup(qint64 nowSeconds, qint64 processStartSeconds,
                                        bool autoCheck) const
{
    if (!autoCheck) {
        return false;
    }
    if (nowSeconds - processStartSeconds < kStartupDelaySeconds) {
        return false;
    }
    if (m_lastSuccessAt == 0) {
        return true;
    }
    return nowSeconds - m_lastSuccessAt >= kCheckIntervalSeconds;
}

bool UpdatePolicy::shouldCheckOnTick(qint64 nowSeconds, bool autoCheck) const
{
    if (!autoCheck || m_lastAttemptAt == 0) {
        return false;
    }
    return nowSeconds - m_lastAttemptAt >= kCheckIntervalSeconds;
}

void UpdatePolicy::deriveFromManifest(const UpdateManifest &manifest, bool success)
{
    UpdateStatus status;
    status.version = manifest.version;
    status.notes = manifest.notes;
    status.publishedAt = manifest.publishedAt;
    status.hasResult = success;

    if (manifest.revoked) {
        status.state = UpdateState::Revoked;
    } else {
        const int comparison = compareVersionStrings(manifest.version, m_localVersion);
        if (comparison > 0) {
            status.state = manifest.version == m_skippedVersion ? UpdateState::Skipped
                                                                : UpdateState::UpdateAvailable;
        } else {
            status.state = UpdateState::UpToDate;
        }
    }

    m_known = status;
    m_hasKnownResult = true;
    m_status = status;
    m_redDot = status.state == UpdateState::UpdateAvailable
               && status.version != m_acknowledgedVersion;
}

} // namespace jiwei::update
