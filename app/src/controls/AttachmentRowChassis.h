// **附件行的行底盘**（架构审查候选 4）：两类附件行——"其它文件"那一行（票 06）与语音的
// 内联播放条（票 10）——共用的那一部分。
//
// 为什么要有它：这两行是同一张卡片上的**同一种东西**（一行附件），而"一样高、一样的行距"
// 此前只写在两处注释里（"与 attachment_file_row 逐字相同"）：两套 36 / 8 / 8 各自一处，
// 改一边忘一边**不会报错**，只会表现成"挂了语音的卡片比挂了 docx 的卡片高一截"。悬停底的
// 画法、右键菜单的开合（建 → exec → accept，不转给父级），以及"复制路径 / 打开所在目录"
// 那两件共同动作同样是两套。收进这里之后：几何与共同动作各只有一处，两行只描述自己的内容。
//
// 它**不是控件、也不认识任何一种行**：一组自由函数 + 常量，行控件在自己的 paintEvent /
// contextMenuEvent / runAction 里调它——与 `controls/AttachmentActionsMenu.h`（菜单"表 → 控件"
// 那一小段）、`windows/file_reveal.h`（打开目录的判定）同一条做法。行的构造、setter 与
// 探针公开面（对象名 / 属性名 / `debug*` 方法）都留在行自己身上，一字不动。
//
// **两行的差异仍归两行**：内容（图标 + 文件名 + 大小 / 播放按钮 + 时间 + 进度）与"打开"
// 那一档（交给系统关联程序 / 就地播放）各写各的；"重新定位"只有"其它文件"那一行有
// （丢了的语音成的是那一行，见 `windows/MissingAttachment.h`）。
//
// **语音行的"打开所在目录"这一档顺带与文件行合并**：此前语音行直接调 `file_reveal`，
// 不抑制、也不反馈；现在两行走同一支（探针抑制 + "文件与所在目录都不在了"的反馈）。
// 这是这一轮**唯一的行为变化**（写进 ADR-0041）。
#pragma once

#include "controls/ConfirmDialog.h" // 打开目录失败时的可见反馈（提示框）
#include "controls/MenuPanel.h"     // 右键菜单（execContextMenu 的入参）
#include "theme/Theme.h"
#include "windows/file_reveal.h" // "打开所在目录"的判定（唯一一份）

#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QRect>
#include <QString>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace attachment_row_chassis
{

// 一行的版式：本体 36 高（圆角 8 的浅底），下面留 8 的**行距**——间距由每一行自己让出来，
// 外层布局的 spacing 因此是 0（与缩略图的 `itemMargin` 同一个手法）。
inline constexpr int kRowHeight = 36;
inline constexpr int kRowGap = 8;
inline constexpr int kPaddingX = 8;
inline constexpr int kCornerRadius = 8;

/// 本体矩形：控件比本体高 `kRowGap`（那一段是行距），本体始终在上方。
inline QRect bodyRect(const QWidget *row)
{
    return QRect(0, 0, row->width(), kRowHeight);
}

/// 悬停底：圆角浅底铺满本体（自绘——QSS 的 background 会把圆角铺成直角，两行的 paintEvent
/// 都因此是自绘的）。
inline void paintBody(const QWidget *row, QPainter &painter)
{
    QPainterPath body;
    body.addRoundedRect(QRectF(bodyRect(row)), kCornerRadius, kCornerRadius);
    painter.fillPath(body, Theme::color(ThemeColor::HoverColor));
}

/// 右键菜单开合：**建好的菜单进来，这里只负责 exec 与 accept**（菜单由
/// `attachment_actions_menu::build` 建，两行各自给"这一处能不能重新定位"与自己的落点）。
///
/// 不转给父级（卡片的右键菜单是"编辑 / 删除整条记录"，在附件行上弹那个会让人点错东西）；
/// 菜单**无父 + `WA_DeleteOnClose`**（`build` 里设）——"从条目移除"会当场重建列表、这一行
/// 随后被退役销毁，菜单若是它的子控件会在自己的 `exec()` 里被连带销毁。
inline void execContextMenu(MenuPanel *menu, QContextMenuEvent *event)
{
    menu->exec(event->globalPos());
    event->accept();
}

/// 复制路径：**磁盘上的真实位置**（绝对路径）——"粘到别处去用"要的正是它。
/// 刻意不弹提示框：复制是无声动作，每复制一次弹一次框比不提示更烦。
inline void copyPathToClipboard(const QString &path)
{
    QGuiApplication::clipboard()->setText(path);
}

/// 打开所在目录：判定只有一份（`windows/file_reveal.h`），反馈归**行这一处**
/// ——`file_reveal.h` 的文件头写着"失败文案留在各自窗里"，两行是同一处场景，说的是同一句话。
///
/// `suppressed` = 探针抑制（离屏探针里点不了模态框、也不该真的拉起资源管理器）：
/// 抑制的是**动作**——判定照跑，只是不弹（与"打开"那条抑制同一条理由）。
inline void revealInFolder(QWidget *owner, const QString &path, bool suppressed)
{
    if (suppressed) {
        return;
    }
    if (file_reveal::revealInExplorer(path) == file_reveal::RevealOutcome::NothingFound) {
        MessageBoxWindow::information(owner, QStringLiteral("提示"),
                                      QStringLiteral("文件与所在目录都不在了"));
    }
}

/// 右键"从条目移除"的落点：调用方装的那一个回调，**没装 = 没有那一项**
/// （待存区里那些还没落盘的行就是这样——它们刚被挑进来，移除就是丢掉那一项）。
inline void runRemoveAction(const std::function<void()> &removeHandler)
{
    if (removeHandler) {
        removeHandler();
    }
}

} // namespace attachment_row_chassis
} // namespace jiwei
