// 应用内录音（票 09 / 需求第 6 条）的**纯口径**：录出来的东西落在哪、叫什么格式、录音中界面上
// 该出现什么、录不成时说哪句话。
//
// **用词**（GLOSSARY 的「语音」那一节）：这一层说的是**动作**——"录一段"（所以叫 `voice_recording`、
// `recordButtonText()` 是「录音」/「停止」）；那一段东西成为附件之后是**语音**，类别是
// `AttachmentKind::kVoice`，卡片上它是语音附件（`recordings/` 下的那个文件本身也叫录音，
// 那是 GLOSSARY 允许的"动作或那个文件本身"）。
//
// 为什么单独一个模块：这一票的每一条验收都是"判错是静默的"——
//   - 落点写成绝对路径 = 核心把录音当**引用型**（永远不清理，数据目录里攒孤儿）；
//   - 扩展名不是 m4a = 需求第 6 条明写的那一档；
//   - 录不成时不给话 = 用户以为"按了没反应"；
//   - 失败的那句话若各写一份，探针说 A、弹出来的是 B（本仓反复踩过的漂移）。
//
// "按下录音"的另一半——真的开麦克风、真的写文件——在 `audio/VoiceRecorder` 里。那一步只能
// **真机验**（规格的"不写单测的部分"就是这么定的：真麦克风不适合进单元测试），所以判定与文案
// 全部留在这一层，于是它们测得到，而那一层只剩"把 Qt 的报错号端过来"。
#pragma once

#include "durationtext.h" // formatMediaTime：已录时长与视频角标/播放窗同一份口径
#include "dictation/Microphone.h" // 失败档只有一套（票 04 起）

#include <QString>

namespace jiwei
{
namespace voice_recording
{

/// 自产录音的落点（规格第 4 条）：数据目录下的 `recordings/`。
///
/// **必须是相对路径**才成得了自产附件：核心按路径形状判来源（`attachments::source_of`），
/// 绝对路径会被当成**引用型**——那种附件永远不进清理（ADR-0032），于是"取消/删条目之后
/// 数据目录里不该留的录音"就永远留着。
inline QString recordingsDir()
{
    return QStringLiteral("recordings");
}

/// 录音在条目里存的那个相对路径（自产 = 数据目录内的相对路径）。
inline QString recordingRelativePath(const QString &id)
{
    return recordingsDir() + QLatin1Char('/') + id + QStringLiteral(".m4a");
}

/// 录音在磁盘上的绝对位置（交给录音后端写文件用）。
inline QString recordingAbsolutePath(const QString &dataPath, const QString &id)
{
    return dataPath + QLatin1Char('/') + recordingRelativePath(id);
}

/// 录音目录的绝对位置（不存在时要建出来，否则后端写不进文件）。
inline QString recordingsPath(const QString &dataPath)
{
    return dataPath + QLatin1Char('/') + recordingsDir();
}

/// 已录时长的文案：`"0:05"`。与视频角标的时长、播放窗的"当前位置 / 总长"**同一份口径**
/// （`formatMediaTime`）——录制中那个跳动的数字与存下来那段音频的长度必须是同一个写法，
/// 否则用户会怀疑"我录了 5 秒，怎么存下来是 0:05 的另一个东西"。
inline QString elapsedText(qint64 milliseconds)
{
    return formatMediaTime(milliseconds);
}

/// 录音按钮上的字：没在录是「录音」，录着是「停止」。
///
/// **它从来不是屏幕上看得见的东西**：那颗按钮是圆形图标按钮（一个麦克风），这个字只作**提示**与
/// **无障碍名**（见 `controls/VoiceRecordBar.h`）。判定本身留着——"现在该说录音还是停止"只有这一处。
inline QString recordButtonText(bool recording)
{
    return recording ? QStringLiteral("停止") : QStringLiteral("录音");
}

/// 录音按钮画的那张图标：**永远是一个波形**（听写那颗是麦克风，用户点名互换）。
///
/// 用户点名的形态："点击过后不需要换图标……只需要原本的图标变红"。所以"在不在录"这件事
/// **不由图标形状表达**，而由它的**颜色**（`recordIconAlerts`）——探针按这个稳定名字断言。
inline const char *recordIconName()
{
    return "waveform";
}

/// 录着的时候图标变**红**（`ThemeColor::StatusRed`）——这是屏幕上唯一的"正在录"信号
/// （**不是背景**：背景一直是那颗按钮本来的浅底，用户点名过）。
inline bool recordIconAlerts(bool recording)
{
    return recording;
}

inline QString recordTooltip()
{
    return QStringLiteral("录一段语音，成为这条记录的附件");
}

/// 录音中那一颗的提示：此时按下去是**停止**（不再是"开始录"）。
/// 提示说的事必须与按下去真会发生的事一致——按钮上已经不写字了，提示就是它唯一的说明。
inline QString recordTooltipFor(bool recording)
{
    return recording ? QStringLiteral("停止这一段，成为附件") : recordTooltip();
}

/// 录音的**入口**（需求第 6 条：添加面板与行内编辑卡**各有**一颗录音按钮；票 12 起快速记录窗
/// 也有它自己那一颗）。
///
/// 窗口同一时刻只该有一个录音在跑（两处一起录，系统默认麦克风会打架），所以"现在是谁在录"
/// 必须是一个有名字的状态，而不是两个控件各自记一个布尔。探针按 `entryPointName` 断言。
///
/// **一个窗口一个会话**：时间线窗那一个管着 `Input` 与 `Edit` 两栏，快速记录窗那一个管着
/// `Quick`（`VoiceRecordSession` 每个窗口一个实例，见那个模块的文件头）。
enum class EntryPoint
{
    None,
    Input, // 时间线"添加"面板
    Edit,  // 时间线行内编辑卡
    Quick, // 快速记录窗
};

inline const char *entryPointName(EntryPoint point)
{
    switch (point) {
    case EntryPoint::Input: return "input";
    case EntryPoint::Edit: return "edit";
    case EntryPoint::Quick: return "quick";
    case EntryPoint::None: break;
    }
    return "none";
}

/// 录不成的原因（**用户看得见的那一档**，需求第 6 条与票 09 的失败验收）。
///
/// 为什么要有这一档而不是直接显示后端那句话：后端给的是英文技术文案（`Could not open
/// audio input`），而需求要的是"没有麦克风 / 被别的程序占用 / 权限被拒"这三件事各说各的。
///
/// 票 04 起档本身收进 `microphone::Failure`（听写共用），这里留一个别名，
/// 现有的 `voice_recording::Failure::X` 调用点不用改。
using Failure = microphone::Failure;

/// 失败时给用户看的那句话（**唯一一份字面量**：提示框、探针、端到端脚本都读它）。
///
/// `detail` 只在后端给了技术原因时补在末尾（`Unknown` 那一档尤其需要它，否则"录音没能开始"
/// 什么都没说清）；其余各档自己已经把原因说全了，不再拼后端那句英文。
inline QString failureText(Failure failure, const QString &detail = QString())
{
    const auto withDetail = [&detail](const QString &text) {
        return detail.isEmpty() ? text : QStringLiteral("%1（%2）").arg(text, detail);
    };
    switch (failure) {
    case Failure::NoInputDevice:
        return QStringLiteral("没有找到可用的麦克风，这段录音没有录上。");
    case Failure::DeviceInUse:
        // **不把猜测说成事实**：`ResourceError` 那一档后端只给一句话，我们分不清"被别的程序占着"
        // 还是"这台设备打不开"，所以把最常见的成因作为**提示**说出来，而不是断言。
        return QStringLiteral("麦克风打不开（可能被别的程序占用了），这段录音没有录上。");
    case Failure::PermissionDenied:
        return QStringLiteral("系统不允许访问麦克风（权限被拒），这段录音没有录上。");
    case Failure::NotWritable:
        return QStringLiteral("录音文件写不进数据目录，这段录音没有录上。");
    case Failure::UnsupportedFormat:
        return QStringLiteral("这台机器上的录音后端不支持 m4a（AAC），这段录音没有录上。");
    case Failure::Unknown:
        return withDetail(QStringLiteral("录音没能开始，这段录音没有录上。"));
    case Failure::None:
        break;
    }
    return QString();
}

/// 后端的报错号 + 那句话 → 上面那一档。
///
/// 号是**裸 int**（Qt 的 `QMediaRecorder::Error`：`ResourceError=1` / `FormatError=2` /
/// `NetworkError=3` / `AccessDeniedError=4` / `LocationNotWritable=5`）：这样这个模块不必把
/// QtMultimedia 拖进来（否则单元测试也要跟着链它），而"号 → 档"这条映射照旧能被钉住。
///
/// **先看那句话，再看号**——同一个号兜着两种情形，只按号说会说出假话。实测（真机，把
/// `recordings/` 的写权限用 icacls 拒掉）：号是 `AccessDeniedError`(4)、原文是
/// `Cannot open the output location for writing`。只按号翻译会告诉用户"系统不允许访问**麦克风**"
/// ——麦克风好好的，写不进去的是**文件**，而这句话会把人支到系统设置的麦克风权限上去。
///
/// 所以：那句话说的是**输出/文件**且没说设备 → `NotWritable`；说的是**设备/输入/采集**且带
/// 权限字样 → `PermissionDenied`；其余落到号本身那一档（`FormatError` 就是格式、
/// `LocationNotWritable` 就是写不进去；`ResourceError` 在 Windows 上最常见的是被独占）。
inline Failure failureFromRecorderError(int errorCode, const QString &backendMessage)
{
    const QString message = backendMessage.toLower();
    const auto mentions = [&message](const char *needle) {
        return message.contains(QLatin1String(needle));
    };
    const bool aboutFile = mentions("output") || mentions("file") || mentions("location")
                           || mentions("write") || mentions("muxer") || mentions("path");
    const bool aboutDevice = mentions("audio input") || mentions("device")
                             || mentions("microphone") || mentions("capture") || mentions("input");
    if (aboutFile && !aboutDevice) {
        return Failure::NotWritable;
    }
    if (mentions("denied") || mentions("permission") || mentions("access")) {
        return Failure::PermissionDenied;
    }
    switch (errorCode) {
    case 1: return Failure::DeviceInUse; // ResourceError：设备打不开 / 被占着
    case 2: return Failure::UnsupportedFormat;
    case 4: return Failure::PermissionDenied;
    case 5: return Failure::NotWritable;
    default: return Failure::Unknown;
    }
}

} // namespace voice_recording
} // namespace jiwei
