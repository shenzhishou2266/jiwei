// 检查更新的时机与 8 状态机（ADR-0142 / ADR-0143 / ADR-0144 的更新部分）。
//
// 纯逻辑：注入时钟（UTC Unix 秒）与已持久化的四个字段，不碰网络、不碰界面。
// 应用级 `UpdateService` 只负责把结果写回 settings.json 并驱动重绘。
#pragma once

#include <QString>

#include "update/Manifest.h"

namespace jiwei::update
{

enum class UpdateState
{
    Idle,            ///< 从未检查
    Checking,        ///< 自动 / 手动触发
    UpToDate,        ///< 远端 ≤ 本地
    UpdateAvailable, ///< 远端 > 本地，未跳过、未撤回
    Skipped,         ///< 远端 == 跳过版本
    Revoked,         ///< 最新版 revoked
    NoRelease,       ///< 404 / 无可用发布
    Failed,          ///< 网络 / 解析 / 版本错
};

QString updateStateName(UpdateState state);

struct UpdateStatus
{
    UpdateState state = UpdateState::Idle;
    QString version;
    QString notes;
    QString publishedAt;
    QString error;
    /// 本次检查失败、但上一次成功结果还在时，给「有新版」补一句「本次检查失败」。
    QString failureNote;
    bool hasResult = false;
};

/// 自动检查的节奏（秒）。启动后 30 秒；之后按墙钟每 24 小时。
inline constexpr qint64 kStartupDelaySeconds = 30;
inline constexpr qint64 kCheckIntervalSeconds = 24 * 60 * 60;

class UpdatePolicy
{
public:
    explicit UpdatePolicy(const QString &localVersion = QString());

    void setLocalVersion(const QString &version) { m_localVersion = version; }

    /// 从 settings.json 恢复持久化字段（不重置当前内存结果）。
    void restore(qint64 lastAttemptAt, qint64 lastSuccessAt, const QString &skippedVersion,
                 bool autoCheck);

    void beginCheck(qint64 nowSeconds);
    void succeed(const UpdateManifest &manifest, qint64 nowSeconds);
    void noRelease(qint64 nowSeconds);
    void fail(const QString &reason, qint64 nowSeconds);

    /// 跳过当前「有新版」的版本；没有可跳过的版本时不动。
    void skipCurrent();
    /// 清空跳过版本；若上次结果仍是更高版本，回到「有新版」。
    void unskip();

    /// 打开「关于」后清红点；同一版本不再亮，更高版本再亮。
    void markAboutSeen();

    /// 启动 30 秒后是否该查：自动检查开，且从未成功或距上次成功 ≥ 24 小时。
    bool shouldCheckAtStartup(qint64 nowSeconds, qint64 processStartSeconds, bool autoCheck) const;
    /// 墙钟到期：上次尝试 + 24 小时。失败不自动重试（失败也写了 attempt）。
    bool shouldCheckOnTick(qint64 nowSeconds, bool autoCheck) const;

    const UpdateStatus &status() const { return m_status; }
    bool hasRedDot() const { return m_redDot; }
    bool isChecking() const { return m_status.state == UpdateState::Checking; }

    qint64 lastAttemptAt() const { return m_lastAttemptAt; }
    qint64 lastSuccessAt() const { return m_lastSuccessAt; }
    QString skippedVersion() const { return m_skippedVersion; }
    bool autoCheck() const { return m_autoCheck; }

private:
    void deriveFromManifest(const UpdateManifest &manifest, bool success);

    QString m_localVersion;
    qint64 m_lastAttemptAt = 0;
    qint64 m_lastSuccessAt = 0;
    QString m_skippedVersion;
    bool m_autoCheck = true;

    UpdateStatus m_status;
    /// 上一次**成功**的结果（失败时保留；不持久化）。
    bool m_hasKnownResult = false;
    UpdateStatus m_known;
    /// 已经在「关于」页看过的版本（不持久化；重启后重新检查再亮）。
    QString m_acknowledgedVersion;
    bool m_redDot = false;
};

} // namespace jiwei::update
