// 开机自启的**契约**（ADR-0145）：命令行怎么拼、路径怎么比、StartupApproved 怎么读、
// 设置意图与注册表事实怎么对齐。
//
// 纯函数、只依赖 QtCore；真注册表读写住 `lifecycle/Autostart`，测试用唯一值名。
#pragma once

#include <QByteArray>
#include <QString>

namespace jiwei::lifecycle
{

/// HKCU Run 下的值名（用户可在任务管理器里读到）。
inline const QString kAutostartValueName = QStringLiteral("积微");

/// 启动参数；只认这一个，不需要 `--silent`。
inline const QString kAutostartArgument = QStringLiteral("--autostart");

/// `"<exe 绝对路径>" --autostart`（路径用反斜杠、必须带引号）。
QString autostartCommandLine(const QString &exePath);

/// 从 Run 数据里取可执行路径（只认第一段带引号的路径；不合法返回空串）。
QString autostartExecutableFromCommandLine(const QString &commandLine);

/// Run 数据是否指向当前 exe（Windows 路径大小写不敏感）。
bool autostartCommandMatches(const QString &commandLine, const QString &exePath);

enum class StartupApprovedState
{
    Enabled,
    Disabled,
    Unknown,
};

/// 12 字节二进制：首字节 0x03 = 禁用，0x02 / 0x06 = 启用，其他 = 未知（不禁用）。
StartupApprovedState decodeStartupApproved(const QByteArray &bytes);

enum class AutostartStatus
{
    Off,      ///< 设置关、值不在
    On,       ///< 设置开、值在、路径匹配、系统未禁用
    Missing,  ///< 设置开、值不在（被删 / 没写成）
    Disabled, ///< 设置开、值在，但被 Windows「启动应用」禁用
    Stale,    ///< 设置开、值在，但路径不是当前 exe
};

enum class AutostartAction
{
    None,
    RemoveValue, ///< 设置关但我们的值还在：启动时清掉
    RewriteValue ///< 设置开但路径是旧的：启动时改写成当前 exe
};

struct AutostartReconcile
{
    AutostartStatus status = AutostartStatus::Off;
    AutostartAction action = AutostartAction::None;
};

AutostartReconcile reconcileAutostart(bool settingEnabled, bool valuePresent,
                                      bool pathMatches, StartupApprovedState approved);

/// 开发构建：exe 名不是 `积微.exe`，或路径里含 `\build\`。允许开启，只在日志 / 探针里标注。
bool isDevelopmentBuild(const QString &exePath);

/// `ms-settings:startupapps`（打不开时界面显示路径提示）。
QString startupAppsSettingsUri();

/// StartupApproved 原始字节的十六进制（探针 / 日志）。
QString startupApprovedHex(const QByteArray &bytes);

} // namespace jiwei::lifecycle
