// 麦克风的共用口径（票 04）：失败档只有一套，录音与听写各说各的话。
//
// 枚举从 `voice_recording::Failure` 提升到这里（那边保留 `using Failure = microphone::Failure`），
// 于是"没有麦克风 / 被占用 / 权限被拒"这三档不会在两条采集路径上各长一个名字。
#pragma once

#include <QMetaType>
#include <QString>

namespace jiwei
{
namespace microphone
{

enum class Failure
{
    None,
    NoInputDevice,     // 系统里根本没有可用的麦克风
    DeviceInUse,       // 被别的程序占着 / 打不开
    PermissionDenied,  // 系统不允许访问麦克风
    NotWritable,       // 只有录音会出（写文件失败）
    UnsupportedFormat, // 设备不支持我们要的 PCM 格式
    Unknown,
};

} // namespace microphone

namespace dictation
{

/// 听写失败时给用户看的那句话（**唯一一份字面量**）。
///
/// 与录音那几句同档不同词：录音说"这段录音没有录上"，听写说"这段话没有听上"——
/// 混用会让用户以为按错了按钮。
inline QString failureText(microphone::Failure failure, const QString &detail = QString())
{
    switch (failure) {
    case microphone::Failure::NoInputDevice:
        return QStringLiteral("没有找到可用的麦克风，这段话没有听上。");
    case microphone::Failure::DeviceInUse:
        return QStringLiteral("麦克风打不开（可能被别的程序占用了），这段话没有听上。");
    case microphone::Failure::PermissionDenied:
        return QStringLiteral("系统不允许访问麦克风（权限被拒），这段话没有听上。");
    case microphone::Failure::UnsupportedFormat:
        return QStringLiteral("这台机器上的麦克风不支持听写需要的格式，这段话没有听上。");
    case microphone::Failure::NotWritable:
    case microphone::Failure::None:
        break;
    case microphone::Failure::Unknown:
        break;
    }
    return detail.isEmpty() ? QStringLiteral("听写没能开始，这段话没有听上。")
                            : QStringLiteral("听写没能开始，这段话没有听上。（%1）").arg(detail);
}

} // namespace dictation
} // namespace jiwei

Q_DECLARE_METATYPE(jiwei::microphone::Failure)
