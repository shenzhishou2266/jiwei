// 应用级更新检查器（ADR-0142 / ADR-0144）：网络 + 状态机 + 持久化的宿主。
//
// **不归设置页**：页面重建、静默自启到托盘都不能让检查跟着重来。设置页只是观察者。
// 只持久化自动开关 / 上次尝试 / 上次成功 / 跳过的版本；远端版本、notes、失败原因不落盘。
#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

#include "update/UpdatePolicy.h"

class QTimer;

namespace jiwei
{

namespace update
{
class UpdateChecker;
struct UpdateCheckResult;
}

class UpdateService : public QObject
{
    Q_OBJECT

public:
    explicit UpdateService(QObject *parent = nullptr);
    ~UpdateService() override;

    const update::UpdateStatus &status() const { return m_policy.status(); }
    bool hasRedDot() const { return m_policy.hasRedDot(); }
    bool autoCheck() const { return m_policy.autoCheck(); }
    qint64 lastAttemptAt() const { return m_policy.lastAttemptAt(); }
    qint64 lastSuccessAt() const { return m_policy.lastSuccessAt(); }
    QString skippedVersion() const { return m_policy.skippedVersion(); }

    /// 打开「关于」后清红点；同一版本不再亮，更高版本再亮。
    void markAboutSeen();

    /// 手动检查随时可用；自动检查关掉也不影响它。正在检查时忽略。
    void checkNow();

    void skipCurrentVersion();
    void unskip();

    /// 写 settings.json 的 AutoCheckUpdates，并按到期规则决定要不要补一次。
    /// 返回 false 表示设置没能落盘（调用方据此把开关退回已保存值）。
    bool setAutoCheck(bool enabled);

    /// 外部改写 settings.json 后由 MainWindow 调用：重新读四个持久化字段。
    void reloadFromSettings();

    QString releasePageUrl() const;
    /// 打开编译期常量发布页。探针下只记录 URL、不拉起浏览器；失败时界面显示可复制 URL。
    bool openReleasePage();
    QString lastOpenedUrl() const { return m_lastOpenedUrl; }

    /// 测试 / 探针：替换打开 URL 的动作（返回是否成功）。
    void setUrlOpener(std::function<bool(const QUrl &)> opener);

    /// 探针：把清单地址换成本地 HTTP / file://。
    void setManifestUrlForDebug(const QUrl &url);

signals:
    void stateChanged();
    void aboutSeen();

private:
    void onCheckFinished(const update::UpdateCheckResult &result);
    void scheduleStartupCheck();

    update::UpdateChecker *m_checker = nullptr;
    update::UpdatePolicy m_policy;
    QTimer *m_tick = nullptr;
    qint64 m_processStartSeconds = 0;
    bool m_autoSchedule = true;
    std::function<bool(const QUrl &)> m_urlOpener;
    QString m_lastOpenedUrl;
};

} // namespace jiwei
