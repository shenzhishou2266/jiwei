// 更新清单 `version.json` 的解析（ADR-0142 / ADR-0143）。
//
// 只读四个字段：version / notes / published_at / revoked。没有 url / sha256 / size——
// 发布页面是编译期常量，清单不能改变跳转目标。纯函数、只依赖 QtCore。
#pragma once

#include <QByteArray>
#include <QString>

namespace jiwei::update
{

/// 清单字段上限：notes 16KB（UTF-8 字节）。响应体总上限 64KB 由网络层判。
inline constexpr int kMaxNotesBytes = 16 * 1024;

struct UpdateManifest
{
    QString version;
    QString notes;
    QString publishedAt;
    bool revoked = false;
};

enum class ManifestParseError
{
    None,
    InvalidJson,
    MissingVersion,
    InvalidVersion,
    NotesTooLarge,
    WrongType,
};

/// 解析清单。失败时 `error` 填一句给日志的短原因（界面另有固定文案）。
ManifestParseError parseUpdateManifest(const QByteArray &body, UpdateManifest &out,
                                       QString *error = nullptr);

/// 给界面/日志用的短原因。
QString manifestErrorText(ManifestParseError error);

} // namespace jiwei::update
