// 核心（Rust 侧）错误文本的唯一读取点。
//
// FFI 的错误通道只有一条：`jiwei_last_error()` 返回一个线程内静态缓冲。核心的写入函数
// 失败时返回 0 / NULL / -1，**细节只能从这里拿**——此前这个调用散在四处
// （SettingsPage 两处、TimelineWindow、QuickTimelineInputWindow），每处各写一遍
// `QString::fromUtf8(jiwei_last_error())`，而更大一部分失败分支连读都没读，直接
// `return`（用户看不到任何提示）。
//
// 收在这里之后，"失败怎么告诉用户"就只有一种写法：拿到 `CoreError::last()`，
// 空串表示核心没给原因（调用方自己编一句兜底文案）。
#pragma once

#include <QString>

namespace jiwei
{

namespace coreerror
{

/// 最近一次核心调用的错误文本；核心没给原因时返回空串。
QString last();

/// 是否有一条非空错误（用于 `if (coreerror::hasError())` 这类分流）。
bool hasError();

} // namespace coreerror

} // namespace jiwei
