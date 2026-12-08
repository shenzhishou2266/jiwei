// 两个计时器之间的互斥口径（纯函数，不碰 FFI、不碰 Qt 对象）。
//
// 规则本身很小，但它此前**只存在于** `SessionController::conflictMessage()` 里：那段代码
// 通过 `m_other`（构造时互设的兄弟指针）去问"另一侧在不在跑、跑的是不是同一个目标"，再
// 拼一句中文提示。于是这条口径没法单测——要测就得把整个 AppContext、TimerHandles、
// 两个句柄都造出来。它也没有第二个读者，所以任何改动（比如"全局目标也参与互斥"）都不会
// 被任何断言拦住。
//
// 抽成纯函数之后，`SessionRegistry` 只负责"把另一侧的状态查出来传进来"，口径本身可测。
#pragma once

#include <QString>

#include "session/TimerKind.h"

namespace jiwei
{

/// 同一个目标能不能同时被两种计时器计时。
///
/// 三条边界（按当前设计，改动前请先看 `SessionConflictTest`）：
///   1. 只拦**开始**方向：暂停/停止不受限（调用方只在 `!isActive` 时问这条）；
///   2. **全局目标不参与**互斥：它记的是"与具体目标无关"的内容，两个计时器可以各记各的；
///   3. 比的是**目标 id 相等**，不是"有没有目标"。
///
/// 「另一侧有目标、本侧是全局目标」这种组合也**不算冲突**：本侧不是为那个目标计时。
///
/// 返回空串 = 可以开始；否则返回给用户看的提示文案。
QString sessionConflictMessage(TimerKind starting, bool otherActive, const QString &goalId,
                               const QString &otherGoalId, TimerKind other);

} // namespace jiwei
