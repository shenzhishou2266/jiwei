// HKCU Run 的真实现（ADR-0145）。只写当前用户、不需要管理员；StartupApproved 只读。
//
// 契约（引号 / 路径比较 / 首字节解码 / reconcile）住 `lifecycle/AutostartContract`；
// 这一层只做 Win32 注册表 I/O，测试可用唯一值名。
#pragma once

#include <QByteArray>
#include <QString>

#include "lifecycle/AutostartContract.h"

namespace jiwei::lifecycle
{

struct AutostartEntry
{
    bool present = false;
    QString commandLine;
    QByteArray startupApproved;
};

class Autostart
{
public:
    /// 默认值名 `积微`；测试传唯一值名并自行清理。
    explicit Autostart(QString valueName = kAutostartValueName);

    AutostartEntry read() const;

    /// 写 `"<exe>" --autostart`（或给定命令行）。失败返回 false 并填错误码。
    bool write(const QString &commandLine, QString *error = nullptr);
    bool writeCurrentExe(QString *error = nullptr);
    bool remove(QString *error = nullptr);

    AutostartStatus status(bool settingEnabled, const QString &exePath) const;

    /// 启动时的自愈：设置关但值在 → 删；设置开且路径是旧的 → 重写。
    /// 设置开但值不在 **不** 悄悄重写（界面显示「未生效」+ 重新启用）。
    AutostartStatus reconcileAtStartup(bool settingEnabled, const QString &exePath,
                                       QString *error = nullptr);

    static QString currentExePath();

private:
    QString m_valueName;
};

} // namespace jiwei::lifecycle
