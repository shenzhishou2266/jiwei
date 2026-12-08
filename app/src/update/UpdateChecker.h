// 更新检查的网络层（ADR-0142）：只发 1 个 GET 到清单，不下载任何二进制。
//
// 依赖 QtNetwork；界面不直接用它——`update/UpdateService` 是应用级宿主，设置页只观察。
#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QUrl>

#include "update/Manifest.h"

class QNetworkAccessManager;
class QNetworkReply;

namespace jiwei::update
{

struct UpdateCheckResult
{
    enum class Kind
    {
        Success,
        NoRelease, ///< HTTP 404：发布页还没有版本（不是错误）
        Failure,
    };

    Kind kind = Kind::Failure;
    UpdateManifest manifest;
    QString error;
    int httpStatus = 0;
};

Q_DECLARE_METATYPE(jiwei::update::UpdateCheckResult)

class UpdateChecker : public QObject
{
    Q_OBJECT

public:
    explicit UpdateChecker(QObject *parent = nullptr);

    /// 默认是编译期常量清单地址；探针可换成本地 URL / file://。
    void setManifestUrl(const QUrl &url);
    QUrl manifestUrl() const { return m_url; }

    void setUserAgent(const QString &userAgent) { m_userAgent = userAgent; }

    bool isRunning() const { return m_reply != nullptr; }

    /// 发起一次检查；正在检查时忽略（不排第二个请求）。
    void check();

signals:
    void finished(const jiwei::update::UpdateCheckResult &result);

private:
    void finish(UpdateCheckResult result);

    QNetworkAccessManager *m_manager = nullptr;
    QNetworkReply *m_reply = nullptr;
    QUrl m_url;
    QString m_userAgent;
    QByteArray m_body;
    bool m_tooLarge = false;
};

} // namespace jiwei::update
