// 附件行右键菜单的**一份实现**（票 12 的评审抓出来的：`AttachmentFileRow` 与 `VoicePlayerRow`
// 各写了一份几乎逐字相同的"建菜单"循环——无父 + `WA_DeleteOnClose` + 稳定 objectName + 接槽）。
//
// 动作表本身在纯口径里（`windows/MissingAttachment.h` 的 `attachmentActions`：打开 / 打开所在目录 /
// 复制路径 / [重新定位] / 从条目移除），这里只把"表 → 菜单控件"这一小段收成一处。两个用户各给
// 自己的落点（`onAction`）与一条事实（"这一处能不能重新定位"）。
//
// 它住在 app 这一侧而不是 `MissingAttachment.h`：那个头是纯口径（只碰列表与字符串、被
// `jiwei_app_common` 里二十个测试目标链接），把 `MenuPanel`/`QAction` 塞进去等于让每个测试都去
// 链控件。
#pragma once

#include "controls/MenuPanel.h"
#include "windows/MissingAttachment.h"

#include <QAction>
#include <QString>

#include <functional>

namespace jiwei
{
namespace attachment_actions_menu
{

/// 按动作表建一个右键菜单。探针与端到端脚本按**稳定名字**（`actionName` 挂在 `objectName` 上）
/// 认菜单项，不按中文文案（文案是给用户看的，改一个字不该让脚本变红）。
///
/// `relocatable` = "文件丢了、而且这一处接得住重新定位"（判据在 `MissingAttachment.h`）。
inline MenuPanel *build(bool relocatable,
                        const std::function<void(missing_attachment::AttachmentAction)> &onAction)
{
    auto *menu = new MenuPanel();
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    for (missing_attachment::AttachmentAction action :
         missing_attachment::attachmentActions(relocatable)) {
        if (action == missing_attachment::AttachmentAction::Remove) {
            menu->addSeparator(); // 破坏性动作压在最下面（需求第 4 条把"打开"排在首项）
        }
        QAction *item = menu->addAction(missing_attachment::actionLabel(action));
        item->setObjectName(QString::fromLatin1(missing_attachment::actionName(action)));
        QObject::connect(item, &QAction::triggered, menu, [onAction, action]() { onAction(action); });
    }
    return menu;
}

/// 探针：走一次"从条目移除"那一条（与用户点击同一条路径、同一批 `QAction`）。
inline void triggerRemove(MenuPanel *menu)
{
    if (menu == nullptr) {
        return;
    }
    for (QAction *action : menu->actions()) {
        if (action->objectName() == QStringLiteral("remove")) {
            action->trigger();
            return;
        }
    }
}

} // namespace attachment_actions_menu
} // namespace jiwei
