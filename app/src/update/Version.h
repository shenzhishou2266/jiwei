// 版本号比较：严格 `MAJOR.MINOR.PATCH`，只比数字段（ADR-0143）。
//
// 纯函数、只依赖 QtCore。清单解析与检查状态机都只经这里回答"远端是不是更新"，
// 不各自拼字符串比较。
#pragma once

#include <QString>

namespace jiwei::update
{

struct Version
{
    int major = 0;
    int minor = 0;
    int patch = 0;
};

/// 严格解析三段：每段非空、全数字、无前导零（`0` 本身除外）。
/// 缺段 / 多段 / 预发布后缀 / 非数字 / 前导零 / 溢出 → false。
bool parseVersion(const QString &text, Version &out);

/// 远端 vs 本地：-1 更旧、0 相同、1 更新。任一侧非法返回 0（调用方应先 parse）。
int compareVersions(const Version &remote, const Version &local);

/// `parseVersion` 的便捷版：两侧都合法才返回 -1/0/1；否则返回 0。
int compareVersionStrings(const QString &remote, const QString &local);

QString versionToString(const Version &version);

} // namespace jiwei::update
