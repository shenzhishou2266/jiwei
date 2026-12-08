#include "lifecycle/AutostartContract.h"

#include <QDir>
#include <QFileInfo>

namespace jiwei::lifecycle
{

QString autostartCommandLine(const QString &exePath)
{
    const QString native = QDir::toNativeSeparators(QFileInfo(exePath).absoluteFilePath());
    return QStringLiteral("\"%1\" %2").arg(native, kAutostartArgument);
}

QString autostartExecutableFromCommandLine(const QString &commandLine)
{
    const QString text = commandLine.trimmed();
    if (!text.startsWith(QLatin1Char('"'))) {
        return QString();
    }
    const int closing = text.indexOf(QLatin1Char('"'), 1);
    if (closing <= 1) {
        return QString();
    }
    return text.mid(1, closing - 1);
}

bool autostartCommandMatches(const QString &commandLine, const QString &exePath)
{
    const QString stored = autostartExecutableFromCommandLine(commandLine);
    if (stored.isEmpty()) {
        return false;
    }
    const QString left = QDir::cleanPath(QFileInfo(stored).absoluteFilePath()).toLower();
    const QString right = QDir::cleanPath(QFileInfo(exePath).absoluteFilePath()).toLower();
    return left == right;
}

StartupApprovedState decodeStartupApproved(const QByteArray &bytes)
{
    if (bytes.isEmpty()) {
        return StartupApprovedState::Unknown;
    }
    switch (static_cast<unsigned char>(bytes.at(0))) {
    case 0x03:
        return StartupApprovedState::Disabled;
    case 0x02:
    case 0x06:
        return StartupApprovedState::Enabled;
    default:
        return StartupApprovedState::Unknown;
    }
}

AutostartReconcile reconcileAutostart(bool settingEnabled, bool valuePresent, bool pathMatches,
                                      StartupApprovedState approved)
{
    AutostartReconcile result;
    if (!settingEnabled) {
        result.status = AutostartStatus::Off;
        result.action = valuePresent ? AutostartAction::RemoveValue : AutostartAction::None;
        return result;
    }
    if (!valuePresent) {
        result.status = AutostartStatus::Missing;
        return result;
    }
    if (!pathMatches) {
        result.status = AutostartStatus::Stale;
        result.action = AutostartAction::RewriteValue;
        return result;
    }
    result.status = approved == StartupApprovedState::Disabled ? AutostartStatus::Disabled
                                                               : AutostartStatus::On;
    return result;
}

bool isDevelopmentBuild(const QString &exePath)
{
    const QString normalized = QDir::toNativeSeparators(exePath).toLower();
    return QFileInfo(exePath).fileName().compare(QStringLiteral("积微.exe"), Qt::CaseInsensitive)
               != 0
           || normalized.contains(QStringLiteral("\\build\\"));
}

QString startupAppsSettingsUri()
{
    return QStringLiteral("ms-settings:startupapps");
}

QString startupApprovedHex(const QByteArray &bytes)
{
    return QString::fromLatin1(bytes.toHex());
}

} // namespace jiwei::lifecycle
