#include "lifecycle/Autostart.h"

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QCoreApplication>

#include <string>
#include <utility>

namespace jiwei::lifecycle
{

namespace
{
constexpr const wchar_t *kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t *kApprovedKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

QString errorCode(DWORD code)
{
    return QString::number(static_cast<qulonglong>(code));
}

QByteArray readBinaryValue(HKEY root, const wchar_t *keyPath, const QString &valueName,
                           bool *present)
{
    *present = false;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, keyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return {};
    }
    const std::wstring name = valueName.toStdWString();
    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS
        || (type != REG_BINARY && type != REG_SZ) || size == 0) {
        RegCloseKey(key);
        return {};
    }
    QByteArray buffer(int(size), '\0');
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type,
                         reinterpret_cast<LPBYTE>(buffer.data()), &size)
        != ERROR_SUCCESS) {
        RegCloseKey(key);
        return {};
    }
    RegCloseKey(key);
    buffer.resize(int(size));
    *present = true;
    return buffer;
}

QString readStringValue(HKEY root, const wchar_t *keyPath, const QString &valueName,
                        bool *present)
{
    *present = false;
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, keyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return {};
    }
    const std::wstring name = valueName.toStdWString();
    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS
        || (type != REG_SZ && type != REG_EXPAND_SZ) || size < sizeof(wchar_t)) {
        RegCloseKey(key);
        return {};
    }
    QByteArray buffer(int(size), '\0');
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type,
                         reinterpret_cast<LPBYTE>(buffer.data()), &size)
        != ERROR_SUCCESS) {
        RegCloseKey(key);
        return {};
    }
    RegCloseKey(key);
    const auto *wide = reinterpret_cast<const wchar_t *>(buffer.constData());
    const int length = int(size / sizeof(wchar_t));
    int end = 0;
    while (end < length && wide[end] != L'\0') {
        ++end;
    }
    *present = true;
    return QString::fromWCharArray(wide, end);
}
} // namespace

Autostart::Autostart(QString valueName)
    : m_valueName(std::move(valueName))
{
}

AutostartEntry Autostart::read() const
{
    AutostartEntry entry;
    bool present = false;
    entry.commandLine = readStringValue(HKEY_CURRENT_USER, kRunKey, m_valueName, &present);
    entry.present = present;
    if (present) {
        bool approvedPresent = false;
        entry.startupApproved =
            readBinaryValue(HKEY_CURRENT_USER, kApprovedKey, m_valueName, &approvedPresent);
    }
    return entry;
}

bool Autostart::write(const QString &commandLine, QString *error)
{
    HKEY key = nullptr;
    DWORD result = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE,
                                   nullptr, &key, nullptr);
    if (result != ERROR_SUCCESS) {
        if (error != nullptr) {
            *error = errorCode(result);
        }
        return false;
    }
    const std::wstring name = m_valueName.toStdWString();
    const std::wstring data = commandLine.toStdWString();
    result = RegSetValueExW(key, name.c_str(), 0, REG_SZ,
                            reinterpret_cast<const BYTE *>(data.c_str()),
                            DWORD((data.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        if (error != nullptr) {
            *error = errorCode(result);
        }
        return false;
    }
    return true;
}

bool Autostart::writeCurrentExe(QString *error)
{
    return write(autostartCommandLine(currentExePath()), error);
}

bool Autostart::remove(QString *error)
{
    HKEY key = nullptr;
    DWORD result = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key);
    if (result == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (result != ERROR_SUCCESS) {
        if (error != nullptr) {
            *error = errorCode(result);
        }
        return false;
    }
    const std::wstring name = m_valueName.toStdWString();
    result = RegDeleteValueW(key, name.c_str());
    RegCloseKey(key);
    if (result == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (result != ERROR_SUCCESS) {
        if (error != nullptr) {
            *error = errorCode(result);
        }
        return false;
    }
    return true;
}

AutostartStatus Autostart::status(bool settingEnabled, const QString &exePath) const
{
    const AutostartEntry entry = read();
    return reconcileAutostart(settingEnabled, entry.present,
                              autostartCommandMatches(entry.commandLine, exePath),
                              decodeStartupApproved(entry.startupApproved))
        .status;
}

AutostartStatus Autostart::reconcileAtStartup(bool settingEnabled, const QString &exePath,
                                              QString *error)
{
    const AutostartEntry entry = read();
    const AutostartReconcile reconcile =
        reconcileAutostart(settingEnabled, entry.present,
                           autostartCommandMatches(entry.commandLine, exePath),
                           decodeStartupApproved(entry.startupApproved));
    if (reconcile.action == AutostartAction::RemoveValue) {
        if (!remove(error)) {
            return AutostartStatus::Off;
        }
        return AutostartStatus::Off;
    }
    if (reconcile.action == AutostartAction::RewriteValue) {
        if (!write(autostartCommandLine(exePath), error)) {
            return AutostartStatus::Stale;
        }
        return status(settingEnabled, exePath);
    }
    return reconcile.status;
}

QString Autostart::currentExePath()
{
    return QCoreApplication::applicationFilePath();
}

} // namespace jiwei::lifecycle
