#include "lifecycle/SingleInstanceArgs.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace jiwei::lifecycle
{

bool isProbeInvocation(const QStringList &arguments)
{
    for (const QString &argument : arguments) {
        if (argument == QStringLiteral("--show") || argument == QStringLiteral("--grab-page")
            || argument == QStringLiteral("--diagnose")
            || argument == QStringLiteral("--tray-menu-shot")
            || argument == QStringLiteral("--probe-list")) {
            return true;
        }
        const QString head = argument.startsWith(QLatin1String("--")) ? argument.mid(2) : QString();
        if (head.startsWith(QLatin1String("probe-")) || head.startsWith(QLatin1String("debug-"))) {
            return true;
        }
    }
    return false;
}

ActivationRequest activationFromArgs(const QStringList &arguments)
{
    ActivationRequest request;
    request.autostart = arguments.contains(QStringLiteral("--autostart"));
    request.timer = arguments.contains(QStringLiteral("--timer"));
    request.alarm = arguments.contains(QStringLiteral("--alarm"));
    const int pageArg = int(arguments.indexOf(QStringLiteral("--page")));
    if (pageArg >= 0 && pageArg + 1 < arguments.size()
        && !arguments.at(pageArg + 1).startsWith(QLatin1String("--"))) {
        request.page = arguments.at(pageArg + 1);
    }
    return request;
}

QByteArray encodeActivation(const ActivationRequest &request)
{
    QJsonObject object;
    object.insert(QStringLiteral("type"), QStringLiteral("activate"));
    object.insert(QStringLiteral("autostart"), request.autostart);
    object.insert(QStringLiteral("page"), request.page);
    object.insert(QStringLiteral("timer"), request.timer);
    object.insert(QStringLiteral("alarm"), request.alarm);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool decodeActivation(const QByteArray &payload, ActivationRequest &out)
{
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("type")).toString() != QStringLiteral("activate")) {
        return false;
    }
    ActivationRequest request;
    request.autostart = object.value(QStringLiteral("autostart")).toBool();
    request.page = object.value(QStringLiteral("page")).toString();
    request.timer = object.value(QStringLiteral("timer")).toBool();
    request.alarm = object.value(QStringLiteral("alarm")).toBool();
    out = request;
    return true;
}

QString normalizedSettingsPath(const QString &settingsPath)
{
    QString path = settingsPath;
    if (path.isEmpty()) {
        path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
               + QStringLiteral("/积微/settings.json");
    }
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath()).toLower();
}

QString singleInstanceLockName(const QString &settingsPath)
{
    const QByteArray digest =
        QCryptographicHash::hash(normalizedSettingsPath(settingsPath).toUtf8(),
                                 QCryptographicHash::Sha256)
            .toHex()
            .left(16);
    return QStringLiteral("jiwei-single-") + QString::fromLatin1(digest);
}

} // namespace jiwei::lifecycle
