#include "update/UpdateChecker.h"

#include "update/UpdateSources.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace jiwei::update
{

namespace
{
constexpr int kMaxBodyBytes = 64 * 1024;
constexpr int kTransferTimeoutMs = 15000;
} // namespace

UpdateChecker::UpdateChecker(QObject *parent)
    : QObject(parent)
    , m_manager(new QNetworkAccessManager(this))
    , m_url(QUrl(kUpdateManifestUrl))
{
}

void UpdateChecker::setManifestUrl(const QUrl &url)
{
    m_url = url;
}

void UpdateChecker::check()
{
    if (m_reply != nullptr || !m_url.isValid()) {
        return;
    }
    m_body.clear();
    m_tooLarge = false;

    QNetworkRequest request(m_url);
    request.setTransferTimeout(kTransferTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    request.setRawHeader("User-Agent", m_userAgent.toUtf8());
    request.setRawHeader("Accept", "application/json");

    m_reply = m_manager->get(request);
    connect(m_reply, &QNetworkReply::readyRead, this, [this]() {
        if (m_reply == nullptr) {
            return;
        }
        m_body.append(m_reply->readAll());
        if (m_body.size() > kMaxBodyBytes) {
            m_tooLarge = true;
            m_reply->abort();
        }
    });
    connect(m_reply, &QNetworkReply::finished, this, [this]() {
        if (m_reply == nullptr) {
            return;
        }
        QNetworkReply *reply = m_reply;
        m_reply = nullptr;
        m_body.append(reply->readAll());
        reply->deleteLater();

        UpdateCheckResult result;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.httpStatus = status;

        if (m_tooLarge || m_body.size() > kMaxBodyBytes) {
            result.kind = UpdateCheckResult::Kind::Failure;
            result.error = QStringLiteral("更新信息格式不正确");
            finish(result);
            return;
        }
        if (status == 404) {
            result.kind = UpdateCheckResult::Kind::NoRelease;
            finish(result);
            return;
        }
        if (status >= 400) {
            // HTTP 错误先按状态码说：Qt 对 5xx 也会给 reply->error()，不能笼统说"无法连接"。
            result.kind = UpdateCheckResult::Kind::Failure;
            result.error = QStringLiteral("服务器返回 %1").arg(status);
            finish(result);
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            result.kind = UpdateCheckResult::Kind::Failure;
            switch (reply->error()) {
            case QNetworkReply::TimeoutError:
                result.error = QStringLiteral("网络超时");
                break;
            case QNetworkReply::HostNotFoundError:
            case QNetworkReply::ConnectionRefusedError:
            case QNetworkReply::RemoteHostClosedError:
            case QNetworkReply::ProxyConnectionRefusedError:
            case QNetworkReply::ProxyNotFoundError:
            case QNetworkReply::SslHandshakeFailedError:
                result.error = QStringLiteral("无法连接更新服务器");
                break;
            default:
                result.error = QStringLiteral("无法连接更新服务器");
                break;
            }
            finish(result);
            return;
        }
        if (status < 200 || status >= 300) {
            result.kind = UpdateCheckResult::Kind::Failure;
            result.error = QStringLiteral("服务器返回 %1").arg(status);
            finish(result);
            return;
        }

        UpdateManifest manifest;
        QString parseError;
        const ManifestParseError parseResult =
            parseUpdateManifest(m_body, manifest, &parseError);
        if (parseResult != ManifestParseError::None) {
            result.kind = UpdateCheckResult::Kind::Failure;
            result.error = manifestErrorText(parseResult);
            finish(result);
            return;
        }
        result.kind = UpdateCheckResult::Kind::Success;
        result.manifest = manifest;
        finish(result);
    });
}

void UpdateChecker::finish(UpdateCheckResult result)
{
    emit finished(result);
}

} // namespace jiwei::update
