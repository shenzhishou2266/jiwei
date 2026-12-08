// 闹钟写失败的**类别**（ADR-0138）：页面只按类别决定“回填说明行 / 回滚 / 弹保存失败”，
// 不再拿核心的中文原文做字符串比较。原文仍保留在 `AlarmMutationResult::error` 里给用户看。
//
// 这里是核心文本 → 类别的**唯一适配点**。以后核心若通过 FFI 直接返回错误码，只换这个函数，
// 页面与测试不用动。
#pragma once

#include <QString>

namespace jiwei
{

enum class AlarmErrorKind
{
    None,
    /// 用户输入不合法：页名 / 时间 / 文本 / 音效 / 重名 / 最后一页。
    Validation,
    /// 到上限：8 页 / 每页 20 条。
    Capacity,
    /// 页 / 闹钟 id 已经不在磁盘上（快照过期）。
    NotFound,
    /// I/O 或未知错误：文件没写成。也是“没有给出原因”的兜底。
    SaveFailed,
};

/// 一次写事务的结果：成功与否 + 类别 + 核心原文 + 可选载荷（新建时的 id）。
struct AlarmMutationResult
{
    bool success = false;
    /// 失败类别；`success == true` 时是 `None`。
    AlarmErrorKind kind = AlarmErrorKind::None;
    QString error;
    /// `addPage` / `addAlarm` 成功时的新 id；其余操作为空。
    QString id;

    explicit operator bool() const { return success; }
};

/// 用户输入 / 上限这类“可以在对话框说明行里回填、然后重试”的失败。
inline bool alarmErrorIsInput(AlarmErrorKind kind)
{
    return kind == AlarmErrorKind::Validation || kind == AlarmErrorKind::Capacity;
}

inline AlarmErrorKind alarmErrorKind(const QString &message)
{
    if (message.isEmpty()) {
        return AlarmErrorKind::SaveFailed;
    }
    if (message.startsWith(QStringLiteral("闹钟页不存在"))
        || message.startsWith(QStringLiteral("闹钟不存在"))) {
        return AlarmErrorKind::NotFound;
    }
    if (message == QStringLiteral("最多 8 个闹钟页")
        || message == QStringLiteral("每页最多 20 条")) {
        return AlarmErrorKind::Capacity;
    }
    if (message == QStringLiteral("页名不能为空")
        || message == QStringLiteral("页名最多 16 个字")
        || message.startsWith(QStringLiteral("已经有同名页"))
        || message == QStringLiteral("这是最后一页，不能删除。")
        || message.startsWith(QStringLiteral("时间格式应为 HH:mm"))
        || message.startsWith(QStringLiteral("未知音效"))
        || message == QStringLiteral("文本最多 24 个字")
        || message.startsWith(QStringLiteral("应响日不合法"))
        || message.startsWith(QStringLiteral("应响时分不合法"))) {
        return AlarmErrorKind::Validation;
    }
    return AlarmErrorKind::SaveFailed;
}

} // namespace jiwei
