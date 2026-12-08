#include "update/Version.h"

#include <QStringList>

#include <limits>

namespace jiwei::update
{

namespace
{
bool parseSegment(const QString &text, int &out)
{
    if (text.isEmpty()) {
        return false;
    }
    if (text.size() > 1 && text.startsWith(QLatin1Char('0'))) {
        return false; // 前导零不是严格 SemVer
    }
    qint64 value = 0;
    for (const QChar ch : text) {
        if (ch < QLatin1Char('0') || ch > QLatin1Char('9')) {
            return false;
        }
        value = value * 10 + (ch.unicode() - '0');
        if (value > std::numeric_limits<int>::max()) {
            return false;
        }
    }
    out = int(value);
    return true;
}
} // namespace

bool parseVersion(const QString &text, Version &out)
{
    const QStringList parts = text.split(QLatin1Char('.'));
    if (parts.size() != 3) {
        return false;
    }
    Version parsed;
    if (!parseSegment(parts.at(0), parsed.major) || !parseSegment(parts.at(1), parsed.minor)
        || !parseSegment(parts.at(2), parsed.patch)) {
        return false;
    }
    out = parsed;
    return true;
}

int compareVersions(const Version &remote, const Version &local)
{
    if (remote.major != local.major) {
        return remote.major > local.major ? 1 : -1;
    }
    if (remote.minor != local.minor) {
        return remote.minor > local.minor ? 1 : -1;
    }
    if (remote.patch != local.patch) {
        return remote.patch > local.patch ? 1 : -1;
    }
    return 0;
}

int compareVersionStrings(const QString &remote, const QString &local)
{
    Version remoteVersion;
    Version localVersion;
    if (!parseVersion(remote, remoteVersion) || !parseVersion(local, localVersion)) {
        return 0;
    }
    return compareVersions(remoteVersion, localVersion);
}

QString versionToString(const Version &version)
{
    return QStringLiteral("%1.%2.%3")
        .arg(version.major)
        .arg(version.minor)
        .arg(version.patch);
}

} // namespace jiwei::update
