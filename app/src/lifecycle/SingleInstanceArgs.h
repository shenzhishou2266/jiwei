// 单实例的**参数分类与激活消息**（ADR-0146）。
//
// 纯逻辑：探针绕过、第二个进程带什么、消息怎么编解码、锁名怎么从 settings.json 路径算。
// 真命名管道住 `lifecycle/SingleInstance`。
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace jiwei::lifecycle
{

struct ActivationRequest
{
    bool autostart = false;
    QString page;
    bool timer = false;
    bool alarm = false;
};

/// 探针 / 截图 / 诊断一律不参与单实例（并行 ctest 与截图脚本会互相唤醒）。
/// 清单：`--show`、`--grab-page`、`--probe-*`、`--debug-*`、`--diagnose`、
/// `--tray-menu-shot`、`--probe-list`。
bool isProbeInvocation(const QStringList &arguments);

/// 从 argv 构建激活请求（只认 --autostart / --page <name> / --timer / --alarm）。
ActivationRequest activationFromArgs(const QStringList &arguments);

/// 一行 JSON：{"type":"activate","autostart":false,"page":"settings","timer":false,"alarm":false}
QByteArray encodeActivation(const ActivationRequest &request);

/// 解析失败返回 false；调用方只做「唤出」，不崩。
bool decodeActivation(const QByteArray &payload, ActivationRequest &out);

/// 锁名 = `jiwei-single-` + sha256(规范化 settings 路径).left(16)。
/// 空路径回落到通用配置目录下的同名文件。
QString singleInstanceLockName(const QString &settingsPath);

/// 规范化的 settings 路径（绝对、cleanPath、小写）。
QString normalizedSettingsPath(const QString &settingsPath);

} // namespace jiwei::lifecycle
