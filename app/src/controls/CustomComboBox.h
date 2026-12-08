// 时间线 / 快速记录共用的控件与版式：这里两窗各自复制了一份的同名样式
// （时间线窗与快速记录窗的自定义下拉框、
//  AddImageButton 的 Path Data 完全相同，只是尺寸/字号不同）。
#pragma once

#include "controls/MenuPanel.h"
#include "theme/Theme.h"
#include "windows/TimelineRows.h"

#include <QComboBox>
#include <QDateTime>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStringList>

// ---- 两窗"附件 + 文字"输入区的共用版式（按现行版式，逻辑像素）----
//
// 快速记录窗与时间线添加面板是同一套结构（输入框 / 图片预览流式布局 / 底部按钮行），
// 差异只在几处数值上，因此把"相同的部分"集中在这里，两窗引用同一份常量：
//   预览缩略图两处都是 × 按钮 20x20 圆角 10 字号 12、距右上各内缩 4
//   预览项间距缩略图边框外边距="0,0,8,8" → 间距由**每项**的边距给出，
//                所以 FlowLayout 自身的间距必须是 0（否则两个 8 叠成 16）
//   底部按钮行   取消/保存都是 60x36 圆角 8、间距 8、右缘贴 16 内边距；
//                行内边距 = 上 8 / 左右 16 / 下 16（网格外边距="16,8,16,16"）
inline constexpr int kPad16 = 16;              // 各处内边距/外边距的 16
inline constexpr int kInputGap = 8;            // 底部行上边距（外边距的第二个值）
inline constexpr int kRowSpacing = 8;          // 行内控件间距（取消/保存、添加附件与下拉）
inline constexpr int kActionButtonWidth = 60;  // 取消/保存 Button Width
inline constexpr int kActionButtonHeight = 36; // 取消/保存 Button Height
inline constexpr int kActionRadius = 8;        // 取消/保存边框圆角
inline constexpr int kButtonFontSize = 14;     // 默认字号（按钮未显式指定）

// 预览缩略图上限（图片最大宽/最大高）+ 预览项的右下边距（外边距 0,0,8,8）。
inline constexpr int kQuickPreviewImageWidth = 120;   // 快速记录窗
inline constexpr int kQuickPreviewImageHeight = 80;
// 时间线添加面板：**与快速记录窗同档 120x80**（原值是 150x100）。
//
// 为什么改：卡片的**内宽只有 409**，而每一项连自己那 8px 边距要占 `宽 + 8`——
// 150+8=158 时一行只放得下**两张**（`158×3 = 474 > 409`），用户看到"第三张不见了"
// （实测：不是上限、也没裁掉，只是换到了第二行）。120+8=128 时 `128×3 = 384 ≤ 409`，
// 一行三张，与快速记录窗一致。**这是对一处自觉偏离**（观感优先于"逐像素照抄"）。
inline constexpr int kTimelinePreviewImageWidth = 120;
inline constexpr int kTimelinePreviewImageHeight = 80;
inline constexpr int kPreviewItemMargin = 8;
// （这里此前还有一个 `kQuickPreviewMaxHeight = 120`——"预览面板最大高"。
// 票 12 把预览收成共用控件时那个上限就没有了：卡片按内容长高、多出来的行不会被裁。
// 一个没人读的常量会让人以为"还有上限"，所以删掉。）

// 图片预览相对卡片的水平内缩。
//
// 给的是 16（时间线条目列表的外边距="16,8,16,16"），但卡片内层还有 1px 描边，
// 于是"第 16 像素"正落在描边内侧第 1 像素上——图片看着像贴着边框；更明显的是同一张卡片里
// 输入文字按输入框的内边距落在 17，两者错开 16 像素，图片显得被顶到左边。
// 这里取 24：图片左缘与输入文字（卡片内缩 17）只差 7，观感上属于同一列，
// 右侧与底部也各多出 8 的余量。
inline constexpr int kPreviewInset = 24;

namespace jiwei
{

/// 类型下拉的选项文字与"下标 → 分类编号"都取自 `windows/TimelineRows.h` 的口径
/// （`timelineComboLabels()` / `TimelineKind::kWritable`），两个窗口共用同一份：
/// **没有"系统"**——系统条目由核心自动写，不该由用户手工挑。

/// 下拉当前下标 → 分类编号。索引越界时退回"记录"（下拉默认停在第一项）。
inline int timelineKindForComboIndex(int index)
{
    return TimelineKind::kWritable[(index >= 0 && index < TimelineKind::kWritableCount) ? index : 0];
}

/// 类型下拉（对应两处版式的自定义下拉框）：本体自绘（圆角 10、HoverColor 底、
/// TextSecondary 字、右侧箭头 Path "M0,3 L3,6 L6,3" 6x6 + 右边距 8），
/// 弹出列表复用 MenuPanel（与目标选择/报表排序同一套观感，不用平台原生的方角弹出）。
///
/// 两窗的差别只有"框里的字号"：快速记录窗没写字号，取默认 14；
/// 时间线添加面板显式写 12。构造函数用控件自身 font() 的实测像素高作字号，
/// 因此调用方先设好 font 再构造即可（见两处调用点）。
class CustomComboBox : public QComboBox
{
public:
    using QComboBox::QComboBox;

    // 弹出选择面板（菜单式，不用平台原生弹出容器）。鼠标按下会自动走这里；
    // 公开出来是给调试入口（--quick-combo）直接展开用。
    void showPopup() override
    {
        // 弹出菜单是嵌套事件循环；点控件本身关菜单时，Windows 会把这一次点击再送回来。
        // 没有这道闸，第二次点击会在旧菜单还没返回时又开一个新菜单，看起来“点了关不掉”。
        if (m_popupShowing) {
            return;
        }
        m_popupShowing = true;

        // 字号与框内文字同号，菜单文字与框内文字观感一致
        MenuPanel menu(this, m_textPixelSize);
        for (int i = 0; i < count(); ++i) {
            QAction *action = menu.addAction(itemText(i));
            action->setCheckable(true);
            action->setChecked(i == currentIndex());
            action->setData(i);
        }
        // 弹出面板至少和下拉框同宽：右栏的类型下拉是整行宽，菜单却按最短文字量出来
        // 一条窄条，点开像点错了控件。取二者较大值并右对齐到框的右缘。
        const int popupWidth = qMax(width(), menu.sizeHint().width());
        menu.setMinimumWidth(popupWidth);
        const QPoint below = mapToGlobal(QPoint(0, height() + 4));
        QAction *chosen = menu.exec(QPoint(below.x() + width() - popupWidth, below.y()));
        m_popupShowing = false;
        if (chosen == nullptr) {
            // 点空白 / 点控件本身收起：同一次物理点击可能还会再来一次 mousePress，
            // 极短窗口内吞掉它；正常选择菜单项不布防。
            m_popupClosedAtMs = QDateTime::currentMSecsSinceEpoch();
        }
        if (chosen != nullptr) {
            setCurrentIndex(chosen->data().toInt());
        }
    }

    /// 框内文字字号：默认取构造时的 font()，调用方也可显式指定（分析板右栏用得小一号）。
    void setTextPixelSize(int pixelSize)
    {
        if (pixelSize <= 0 || pixelSize == m_textPixelSize) {
            return;
        }
        m_textPixelSize = pixelSize;
        updateGeometry();
        update();
    }

    /// 框的底色 / 描边（主题角色，换主题自动跟着变）。
    ///
    /// 默认是时间线两窗的形态：HoverColor 底、无描边。分析板右栏的面板本身是
    /// SecondaryBackground，下拉再用 HoverColor 就与底同色、看起来像一行纯文字；
    /// 那里改成 CardBackground 底 + BorderColor 描边，才像一块输入框。
    void setFieldAppearance(ThemeColor background, ThemeColor border = ThemeColor::None)
    {
        m_backgroundRole = background;
        m_borderRole = border;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF box = m_borderRole == ThemeColor::None
            ? QRectF(rect())
            : QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(m_borderRole == ThemeColor::None
                           ? QPen(Qt::NoPen)
                           : QPen(Theme::color(m_borderRole), 1.0));
        painter.setBrush(Theme::color(m_backgroundRole));
        painter.drawRoundedRect(box, 10, 10);

        QFont textFont = font();
        textFont.setPixelSize(m_textPixelSize);
        painter.setFont(textFont);
        painter.setPen(Theme::color(ThemeColor::TextSecondary));
        painter.drawText(rect().adjusted(10, 0, -8 - 6 - 8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                         currentText());

        // 箭头 M0,3 L3,6 L6,3（TextSecondary，6x6，右边距 8）
        QPainterPath arrow;
        const qreal cx = width() - 8 - 3.0;
        const qreal cy = height() / 2.0;
        arrow.moveTo(cx - 3, cy - 1.5);
        arrow.lineTo(cx, cy + 1.5);
        arrow.lineTo(cx + 3, cy - 1.5);
        painter.setPen(QPen(Theme::color(ThemeColor::TextSecondary), 1.2));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(arrow);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            if (m_popupShowing) {
                event->accept();
                return;
            }
            if (m_popupClosedAtMs != 0
                && QDateTime::currentMSecsSinceEpoch() - m_popupClosedAtMs <= 400) {
                m_popupClosedAtMs = 0;
                event->accept();
                return;
            }
            showPopup();
            event->accept();
            return;
        }
        QComboBox::mousePressEvent(event);
    }

private:
    // 默认取 font() 的像素高（调用方设 setPixelSize 后即为该值）；未写字号时是 14。
    int m_textPixelSize = font().pixelSize() > 0 ? font().pixelSize() : 14;
    ThemeColor m_backgroundRole = ThemeColor::HoverColor;
    ThemeColor m_borderRole = ThemeColor::None;
    /// 菜单的嵌套事件循环还开着：挡住同一次点击引起的重入 showPopup。
    bool m_popupShowing = false;
    /// 上一次“因点空白/点控件关闭”的时刻；紧随其后的那次 mousePress 只负责关闭。
    qint64 m_popupClosedAtMs = 0;
};

} // namespace jiwei
