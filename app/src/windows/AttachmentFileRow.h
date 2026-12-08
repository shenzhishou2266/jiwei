// "其它文件"那一行：**图标 + 文件名 + 大小**（票 06 / 规格第 14、19、20 条）。
//
// 需求那一格原话："按扩展名的图标 + 文件名 + 大小"、"交给**系统关联程序**打开"、"一律不内置预览"。
// 所以这一行只做三件事：
//   1. 画：图标（`AttachmentKinds.h` 的扩展名表） + 文件名（过长**中间省略**） + 大小（人能读的写法）；
//   2. 左键：交给系统关联程序；文件不在 / 系统没有关联程序时**有可见反馈**；
//   3. 右键：打开 / 打开所在目录 / 复制路径 / 从条目移除（需求第 4 条把"打开"排在首项）。
//
// 票 08 起它还承担**丢失附件**的呈现：文件不在时多一句"文件找不到了"（同一行位置标明，不是
// 静默不显示、也不是静默摘掉），右键多一项"重新定位"。丢了的图片与视频也走这一行
// （`attachment_area::plan` 分流的，见那个模块的理由：没有画面可画的缩略图
// 只会让人以为文件还在）。
//
// **不复制、不改写**（ADR-0032）：它只拿着一份磁盘上的真实路径，应用永远不动那个文件。
//
// 为什么图标是自绘而不是 SVG：与视频的兜底图标同一条理由（`windows/video_thumb_paint.h`
// 的 `paintVideoFallbackIcon`）——卡片重建（改内容、切筛选、数据变更 tick）会反复画它，
// 而 SVG 每次都要重新栅格化；这里只有"一个折角页 + 一个类别标记"这么几个基本图形。
//
// **探针可读性**：这类控件没有 Q_OBJECT，`findChild<T*>` 用不了，所以
//   - 图标/路径/存在与否挂在**控件属性**上（与 `VideoThumb` 同一条约定）；
//   - 文件名与大小的**文本**直接读它俩的 `QLabel`（对象名 `jiweiFileName` / `jiweiFileSize`）——
//     那才是真的画在屏幕上的字，属性里再抄一份反而多一个会漂的副本。丢失那一句同样读
//     `jiweiFileMissing` 那个 `QLabel`（屏幕上写的是什么，只有它说得清）；
//   - **画过几次**（`jiweiFileRowPaints`）只在探针里装（架构审查候选 06）：属性在不在就是
//     "这个控件在不在数"，生产里不挂、`paintEvent` 也不写。
#pragma once

#include "controls/AttachmentActionsMenu.h" // 右键菜单的"表 → 控件"那一小段（与播放条共用）
#include "controls/AttachmentRowChassis.h" // 两类附件行共用的一条底盘（候选 4）
#include "controls/ConfirmDialog.h" // 点开失败时的可见反馈（提示框）
#include "controls/MenuPanel.h"     // 右键菜单（与卡片右键菜单同一套外观）
#include "theme/Theme.h"
#include "windows/AttachmentDisplay.h"
#include "windows/AttachmentFileFacts.h" // exists + size：调用方量好，本控件只呈现
#include "windows/AttachmentIconPaint.h" // 页图标 + 类别标记（与板卡共用）
#include "windows/AttachmentKinds.h"
#include "windows/MissingAttachment.h" // 丢失那一句文案 + 右键动作表（票 08）

#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QUrl>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace attachment_file_row
{

/// 图标类别来自纯口径模块（`windows/AttachmentKinds.h`）：扩展名表与判定都住在那一处，
/// 这里只借它的名字来画。**不再写第二份"哪些扩展名算 Word"**。
using attachment_kinds::FileIcon;

// 一行的版式来自**共用的行底盘**（`controls/AttachmentRowChassis.h`）：本体 36 高、行距 8、
// 左右内缩 8——与语音那条播放条逐字相同是**结构性事实**（两边读同一处常量），不是靠注释自觉。
// 这里只留"其它文件"这一行自己的一样：图标 20x20。
constexpr int kIconSide = 20;

/// 图标本体（固定 20x20）。单独一个控件是为了让布局把位置摆好——
/// 与文字一起在 `paintEvent` 里手摆，宽度会随字体变，那一行的排布就不可预期了。
///
/// 它**不再另存一份探针属性**：图标/角色只由外面那一行报（`jiweiFileRowIcon` /
/// `jiweiFileRowRole`）——两个控件各存一份同一个值，改一处忘一处就是"探针说 A、画的是 B"。
class FileIconGlyph : public QWidget
{
public:
    FileIconGlyph(FileIcon icon, QWidget *parent = nullptr) : QWidget(parent), m_icon(icon)
    {
        setObjectName(QStringLiteral("jiweiFileIcon"));
        setFixedSize(kIconSide, kIconSide);
        Theme::onThemeChanged(this, [this]() { update(); });
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        attachment_icon_paint::paintFileIcon(
            painter, rect(), m_icon, Theme::color(attachment_kinds::iconRoleFor(m_icon)));
    }

private:
    FileIcon m_icon = FileIcon::Unknown;
};

/// 文件名标签：宽度由布局给（`Ignored` 策略 = 不吃自己的 sizeHint），
/// 文本按当前宽度**中间省略**。
///
/// 为什么要一个子类：`QLabel` 自己**不会**省略——它报的 sizeHint 是整串文字的宽度，
/// 布局于是要么把这一行撑宽、要么把右边那个大小挤出去。而"文件名过长时中间省略"正是票 06
/// 的一条验收。中间省略（而不是尾部）的理由：扩展名在末尾，它恰恰是"这是什么文件"那一眼。
class ElidedFileNameLabel : public QLabel
{
public:
    ElidedFileNameLabel(const QString &fullText, QWidget *parent = nullptr)
        : QLabel(parent), m_full(fullText)
    {
        // 字号走 QFont 而不是 QSS：省省略要靠 `fontMetrics()`，而 QSS 的字号要等到
        // polish 之后才落到控件字体上（那一刻算出来的省略宽度是错的）。
        QFont labelFont = font();
        labelFont.setPixelSize(13);
        setFont(labelFont);
        // 字色写在这一处就够：换主题时 `Theme::apply()` 会把样式表里写死的旧主题色就地换成
        // 新主题色（`retintWidgetStyles`），控件不重建。上面那次 `onThemeChanged` 登记只服务
        // 自绘的图标（它按角色现取颜色）。
        setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;")
                          .arg(Theme::current().textPrimary.name()));
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(0);
        setText(fullText);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        applyElision();
    }

private:
    void applyElision()
    {
        const QString shown = fontMetrics().elidedText(m_full, Qt::ElideMiddle, width());
        if (shown != text()) {
            setText(shown);
        }
    }

    QString m_full;
};

/// "其它文件"那一行。`absolutePath` = 磁盘上的**真实位置**（自产附件已拼上数据目录、
/// 引用型就是原路径）——这一行只认它，不自己判来源（那条判据在核心，见
/// `attachment_store::attachmentFullPath`）。
class AttachmentFileRow : public QWidget
{
    // 带 Q_OBJECT：探针要能按类型找到它（`findChild<AttachmentFileRow*>()`，与 `ImageStrip`
    // 同一条理由）——否则只能读属性，而"右键那四项"这件事没有属性可读。
    Q_OBJECT

public:
    /// `file` 是调用方量好的**文件事实**（架构审查候选 05）：存在性与大小一起来自那一轮
    /// （或待存路径建行前那一次显式量法）。本控件**不再自己 stat**——构造函数里没有
    /// `QFileInfo`，`openWithSystem()` 也不临场再问一遍：屏幕上写什么、点下去判什么，
    /// 都是同一份事实。
    explicit AttachmentFileRow(const QString &absolutePath,
                               const attachment_file_facts::Facts &file,
                               QWidget *parent = nullptr)
        : QWidget(parent), m_path(absolutePath)
    {
        setObjectName(QStringLiteral("jiweiFileRow"));
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(attachment_row_chassis::kRowHeight + attachment_row_chassis::kRowGap);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setToolTip(absolutePath);

        // 名字走**唯一那条口径**（`attachment_display`）：卡片上写着的那几个字与搜索匹配的是
        // 同一份判定的两半——写着的（`attachmentDisplayName`，拿不到名字才退回整条路径）与
        // 搜得到的（`attachmentFileName`）只在"拿不到名字"那一档上不同（票 11）。
        m_name = attachment_display::attachmentDisplayName(absolutePath);
        m_icon = attachment_kinds::fileIconForPath(m_name);
        // 文件不在时大小是 `--`（**不是 0 B**），另外在名字与大小之间**明确写一句**
        // "文件找不到了"（票 08）：`--` 只说明"量不到"，它不足以让人看出"这个附件丢了"。
        m_exists = file.exists;
        const QString sizeText =
            attachment_display::fileSizeText(m_exists ? file.size : -1);

        auto *layout = new QHBoxLayout(this);
        // 下边距就是行距：内容因此**垂直居中在本体那 36 里**，而不是含行距的整块里
        layout->setContentsMargins(attachment_row_chassis::kPaddingX, 0,
                                   attachment_row_chassis::kPaddingX,
                                   attachment_row_chassis::kRowGap);
        layout->setSpacing(8);

        layout->addWidget(new FileIconGlyph(m_icon, this), 0);

        auto *nameLabel = new ElidedFileNameLabel(m_name, this);
        nameLabel->setObjectName(QStringLiteral("jiweiFileName"));
        nameLabel->setToolTip(m_name);
        layout->addWidget(nameLabel, 1);

        // 丢失那一句（票 08）。文件在时**不占位**（隐藏的控件不进布局），所以正常行与
        // 票 06 逐像素一致。文字来自 `missing_attachment::missingText()`——视频播放窗、
        // 打开失败的提示框读的是同一份字面量。
        m_missingLabel = new QLabel(missing_attachment::missingText(), this);
        m_missingLabel->setObjectName(QStringLiteral("jiweiFileMissing"));
        m_missingLabel->setStyleSheet(
            QStringLiteral("color: %1; font-size: 12px; background: transparent; border: none;")
                .arg(Theme::current().statusRed.name()));
        m_missingLabel->setVisible(!m_exists);
        layout->addWidget(m_missingLabel, 0);

        auto *sizeLabel = new QLabel(sizeText, this);
        sizeLabel->setObjectName(QStringLiteral("jiweiFileSize"));
        sizeLabel->setStyleSheet(
            QStringLiteral("color: %1; font-size: 12px; background: transparent; border: none;")
                .arg(Theme::current().textTertiary.name()));
        layout->addWidget(sizeLabel, 0);

        // 探针要读的那些（见文件头）：值都来自上面那几个字段，不是另存一份状态。
        // **名字、大小与丢失那一句不在这里**：那三个的判据是"屏幕上写的是什么"，探针读的是
        // 那几个 `QLabel` 的文本（属性里再抄一份只会多一个会漂的副本）。
        setProperty("jiweiFileRowPath", m_path);
        setProperty("jiweiFileRowIcon", QString::fromLatin1(attachment_kinds::iconName(m_icon)));
        setProperty("jiweiFileRowRole",
                    QString::fromLatin1(attachment_kinds::iconRoleName(m_icon)));
        setProperty("jiweiFileRowExists", m_exists);
        // 重绘计数**不在这里挂**（架构审查候选 06）：生产里没有读者，探针第一次读到时
        // 才打上 `jiweiFileRowPaints` 标记（见 `probes/ProbeReport.h`）。paintEvent 只看
        // 属性在不在，所以生产里每一帧都少一次 QVariant 写。
        setProperty("jiweiFileRowOpenCalls", 0);
        Theme::onThemeChanged(this, [this]() { update(); });
    }

    /// "从条目移除"该做什么由调用方定（添加面板是丢掉一个待存项、编辑卡是少一项、
    /// 卡片上是真的改盘上那条记录）——这一行只负责报事件。
    void setRemoveHandler(std::function<void()> handler) { m_removeHandler = std::move(handler); }

    /// "重新定位"该做什么也由调用方定：**弹文件对话框**是窗口的事（这一行不认识数据目录，
    /// 也不知道要把哪一条记录写回哪里）。文件在时这个回调一次都不会被调到。
    void setRelocateHandler(std::function<void()> handler) { m_relocateHandler = std::move(handler); }

    /// 右键菜单。**只有这一份**：右键走它，探针也走它（`--debug-file-actions` 逐个
    /// `trigger()` 的就是这几个 `QAction`）——另写一份"探针专用的动作"就验不到真的那一份。
    ///
    /// 菜单项由 `missing_attachment::attachmentActions(...)` 给（**唯一的判据**），这里只负责
    /// 摆位置与接槽。传进去的是"**这一处能不能重新定位**"：文件丢了**而且**装了回调才给那一项
    /// ——没装回调还给出那一项，用户点了什么都不发生（添加面板里还没落盘的待存项就是这样）。
    ///
    /// **不设父控件**（两个调用点都不传）：菜单里"从条目移除"会当场重建列表，这一行控件在那
    /// 之后就被退役销毁了；菜单若是它的子控件，会在自己的 `exec()` 里被连带销毁（`exec` 期间
    /// delete 自己）。无父 + `WA_DeleteOnClose` 让它自己收尾。
    MenuPanel *buildContextMenu()
    {
        // "从条目移除"之前留一条分隔线、票 08 的"重新定位"留在它**之前**（修复动作排在破坏动作
        // 前面）、每一项挂稳定名字——这几条与语音那条播放条**是同一份实现**
        // （`controls/AttachmentActionsMenu.h`）。
        return attachment_actions_menu::build(!m_exists && m_relocateHandler != nullptr,
                                              [this](missing_attachment::AttachmentAction action) {
                                                  runAction(action);
                                              });
    }

    /// 探针专用：不真的拉起系统程序、也不弹模态框（模态框在离屏探针里点不了，会把进程挂住）。
    /// **判定本身照跑**（`openFeedbackFor` 的结果照样记进 `jiweiFileRowFeedback`），
    /// 所以探针验的仍是那条真实判据。
    ///
    /// 票 08 起它还抑制"重新定位"的文件对话框（同样是阻塞模态），动作名照记进
    /// `jiweiFileRowLastAction`。
    void debugSetSuppressSystemActions(bool suppress) { m_suppressed = suppress; }

    /// 探针专用：走一次"左键点一下"的那条路（与鼠标点击同一个函数）。
    void debugTriggerOpen() { openWithSystem(); }

protected:
    /// 本体矩形（几何在行底盘里）：控件比本体高 `kRowGap`（下边距），本体始终在上方。
    QRect bodyRect() const { return attachment_row_chassis::bodyRect(this); }

    void paintEvent(QPaintEvent *) override
    {
        // 探针仪表（候选 06）：只有探针装上 `jiweiFileRowPaints` 才数；生产里属性不存在，
        // 这里只是一次只读判断，不写动态属性表，也不为每一帧付一次 QVariant 写。
        const QVariant paints = property("jiweiFileRowPaints");
        if (paints.isValid()) {
            setProperty("jiweiFileRowPaints", paints.toInt() + 1);
        }
        QPainter painter(this);
        attachment_row_chassis::paintBody(this, painter);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && bodyRect().contains(event->pos())) {
            openWithSystem();
        }
        QWidget::mousePressEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        // 不转给父级：卡片的右键菜单是"编辑 / 删除整条记录"，在这一行上弹那个会让人点错东西
        attachment_row_chassis::execContextMenu(buildContextMenu(), event);
    }

private:
    /// 右键菜单那一项 → 干什么。菜单与探针都走这里：探针触发的是 `buildContextMenu()` 交出来的
    /// 同一批 `QAction`（右键走的就是它们），所以"哪一项触发哪件事"只有这一份实现。
    void runAction(missing_attachment::AttachmentAction action)
    {
        switch (action) {
        case missing_attachment::AttachmentAction::Open: openWithSystem(); break;
        case missing_attachment::AttachmentAction::RevealInFolder: revealInFolder(); break;
        case missing_attachment::AttachmentAction::CopyPath: copyPath(); break;
        case missing_attachment::AttachmentAction::Relocate: relocate(); break;
        case missing_attachment::AttachmentAction::Remove:
            attachment_row_chassis::runRemoveAction(m_removeHandler);
            break;
        }
    }

    /// 重新定位（票 08）：把这一项附件指到新位置。**动作记进属性**（探针按它断言"真的走到了
    /// 那一步"），真正的对话框与写盘都在调用方那边——这一行不认识数据目录，也不知道这条记录
    /// 该写回哪个文件。
    ///
    /// 探针抑制时**不弹文件对话框**：`QFileDialog` 是阻塞模态，离屏探针点不了、会把进程挂住
    /// （与"打开"那条抑制同一条理由：抑制的是**动作**，判定与动作名照记）。
    void relocate()
    {
        setProperty("jiweiFileRowLastAction", QStringLiteral("relocate:%1").arg(m_path));
        if (m_suppressed) {
            return;
        }
        if (m_relocateHandler) {
            m_relocateHandler();
        }
    }

    /// 交给系统关联程序（需求第 20 条）。两条失败路径都有**可见反馈**：
    /// 文件不在（`FileMissing`）与系统没有关联程序（`NoAssociatedProgram`）。
    void openWithSystem()
    {
        // 判定读**注入的那份事实**（架构审查候选 05）：这一行从建出来到被点之间可能过了
        // 几轮，但"它当时在不在"是这一行呈现的全部依据；临场再 stat 一次会让同一行上
        // "写着 1.0 KB"与"点下去说找不到"各说一套，也把行控件重新变成碰盘的地方。
        // 文件真在点击前消失时，系统那一步会失败，反馈落到"没有打开它的程序"——
        // 下一次窗口轮次会把这一行换成丢失形态（丢失指纹按轮量）。
        bool accepted = false;
        if (m_exists && !m_suppressed) {
            accepted = QDesktopServices::openUrl(QUrl::fromLocalFile(m_path));
        }
        const attachment_display::AttachmentOpenFeedback feedback =
            attachment_display::openFeedbackFor(m_exists, accepted);
        setProperty("jiweiFileRowOpenCalls", property("jiweiFileRowOpenCalls").toInt() + 1);
        // `accepted` 也报出来：探针抑制时它恒为 0，报告里只有它能把"抑制造成的"与
        // "系统真的拒了"分开（否则 `feedback=noAssociatedProgram` 会被读成后者）
        setProperty("jiweiFileRowAccepted", accepted);
        setProperty("jiweiFileRowFeedback", feedbackName(feedback));
        setProperty("jiweiFileRowLastAction", QStringLiteral("open"));
        switch (feedback) {
        case attachment_display::AttachmentOpenFeedback::None:
            break;
        case attachment_display::AttachmentOpenFeedback::FileMissing:
            // 同一句文案（`missing_attachment::missingText()`）：卡片上写着它、这里说的也是它
            showMessage(missing_attachment::missingText(),
                        QStringLiteral("这个附件指向的文件不在了（被改名、移走或所在的盘没接上）："
                                       "\n%1\n\n可以右键「重新定位」把它指到新位置。")
                            .arg(m_path));
            break;
        case attachment_display::AttachmentOpenFeedback::NoAssociatedProgram:
            // 探针抑制时这一档是"没真的去拉起程序"的副产物，不是"系统真的没有关联程序"——
            // 探针报告里会另写一个 `suppressed=1` 说明这一点。
            showMessage(QStringLiteral("没有打开它的程序"),
                        QStringLiteral("系统里没有能打开这个文件的程序：\n%1\n\n"
                                       "可以装一个对应的程序，或右键「打开所在目录」去别处处理。")
                            .arg(m_name));
            break;
        }
    }

    /// 打开所在目录（判定与反馈都在共用的行底盘里：文件在就定位到它，只是所在目录还在就
    /// 打开目录，两者都不在才说一声）。动作名照记进属性——抑制的是**动作**，名照记。
    void revealInFolder()
    {
        setProperty("jiweiFileRowLastAction", QStringLiteral("reveal:%1").arg(m_path));
        attachment_row_chassis::revealInFolder(this, m_path, m_suppressed);
    }

    /// 复制路径（落在共用的行底盘里）：**磁盘上的真实位置**（绝对路径）——"粘到别处去用"
    /// 要的正是它。刻意不弹提示框：复制是无声动作，每复制一次弹一次框比不提示更烦
    /// （探针从剪贴板读回同一个字符串来验它真的复制了）。
    void copyPath()
    {
        attachment_row_chassis::copyPathToClipboard(m_path);
        setProperty("jiweiFileRowLastAction", QStringLiteral("copy:%1").arg(m_path));
    }

    void showMessage(const QString &title, const QString &text)
    {
        if (m_suppressed) {
            return;
        }
        MessageBoxWindow::information(this, title, text);
    }

    static const char *feedbackName(attachment_display::AttachmentOpenFeedback feedback)
    {
        switch (feedback) {
        case attachment_display::AttachmentOpenFeedback::None: return "none";
        case attachment_display::AttachmentOpenFeedback::FileMissing: return "fileMissing";
        case attachment_display::AttachmentOpenFeedback::NoAssociatedProgram:
            return "noAssociatedProgram";
        }
        return "none";
    }

    QString m_path;
    QString m_name;
    FileIcon m_icon = FileIcon::Unknown;
    bool m_exists = false;
    bool m_suppressed = false;
    /// 丢失那一句（`jiweiFileMissing`）。探针读它的**文本**，不另存一份属性副本。
    QLabel *m_missingLabel = nullptr;
    std::function<void()> m_removeHandler;
    std::function<void()> m_relocateHandler;
};

} // namespace attachment_file_row
} // namespace jiwei
