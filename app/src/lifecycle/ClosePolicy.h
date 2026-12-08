// 关闭窗口与托盘生命周期（ADR-0144）。
//
// 纯判据：`shouldCreateTray = 关闭档 == Tray || 本次是自启会话`。✕ 的动作、首次提示
// 是否该弹也在这里回答；窗口只按答案执行。
#pragma once

#include "lifecycle/CloseBehavior.h"

namespace jiwei::lifecycle
{

enum class CloseAction
{
    HideToTray,
    ExitProcess,
};

/// 托盘是否创建只看两件事：关闭档与本次是不是自启会话。
bool shouldCreateTray(CloseBehavior behavior, bool autostartSession);

/// 标题栏 ✕ 的动作。自启会话不改变 ✕ 的语义（完全退出档仍退出进程）。
CloseAction closeAction(CloseBehavior behavior);

/// 首次「仍在后台运行」提示是否该弹：只有收托盘档、没显示过、且不是探针 / 截图。
bool shouldShowTrayHint(CloseBehavior behavior, bool trayHintShown, bool probeInvocation);

} // namespace jiwei::lifecycle
