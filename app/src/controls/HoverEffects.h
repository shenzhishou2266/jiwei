// 悬停交互：卡片交互样式 / 交互按钮 / 圆形按钮样式
// 行为与系统悬停提示一致。统计页、报表页、主页两页的卡片与按钮都由这里提供。
//
// 实现约束：不使用 QGraphicsEffect 系列。Qt 的图形特效会把控件（含子控件）先渲染到
// 离屏 pixmap、再做模糊，且每次重绘都要重做一遍——滚动容器里卡片从光标下滑过会不断
// 触发悬停动画，特效会把每次滚动步进的 CPU 成本推到 15ms 以上（实测统计页：光标在
// 卡片上 15.95ms/步、在空白处 0.49ms/步）。
//
// 阴影的内存与性能策略（阴影都是预生成的圆角遮罩贴图，绘制只是一次/几次贴图拷贝）：
// - 卡片阴影用共享的九宫格源图（每 (DPR, 圆角) 一张约 0.2MB，全部卡片共用），
//   绘制 = 4 角 1:1 + 4 边拉伸，与卡片尺寸解耦——窗口缩放零重算；
// - 按钮阴影按 (形状, 尺寸, 圆角, DPR) 缓存整贴图（每张 <0.3MB，两页同规格按钮共享）。
#pragma once

#include <QColor>
#include <QFont>
#include <QFrame>
#include <QObject>
#include <QPoint>
#include <QPushButton>
#include <QRectF>
#include <QScrollBar>
#include <QString>

#include "theme/Theme.h"

class QTimer;
class QVariantAnimation;

namespace jiwei
{

/// 延迟出现的悬停提示（初始延迟）。
/// 用于"一个控件内多个热区"的自绘控件：热区切换时已显示的提示立即换内容，
/// 未显示则等待延迟；同一热区内移动不重复调用 QToolTip::showText（避免提示抖动）。
class HoverTooltip : public QObject
{
    Q_OBJECT

public:
    explicit HoverTooltip(QWidget *owner);

    /// index < 0 表示离开热区；globalPos 用于定位提示。
    void updateTarget(int index, const QString &text, const QPoint &globalPos);

private:
    QWidget *m_owner = nullptr;
    QTimer *m_timer = nullptr;
    QString m_text;
};

/// 悬停卡片：悬停时上浮 2px（0.2s），外观按当前设计卡片语义三选一。
///
/// - 阴影模式（setShadowStyle）：
///   无描边，常态 4% 阴影、悬停 8%。阴影来自共享的九宫格贴图（圆角矩形遮罩模糊），
///   绘制时按悬停进度调整整体不透明度——与阴影动画同观感。
///   贴图需要卡片四周留出绘制余量，因此卡片本体从控件矩形内缩 margin：
///   调用方需把布局间距减去 2*margin，视觉间距才按当前设计。
/// - 描边模式（setBorderStyle，目标卡片描边样式 / 报表目标条目）：
///   无阴影，常态描边、悬停加粗 0.5px（描边动画 1→1.5），
///   描边颜色不随悬停变化。
/// - 阴影+描边模式（setShadowBorderStyle，基于卡片交互样式的
///   卡片样式 / 目标卡样式：阴影动画之外还带 1px BorderColor 描边）。
///   描边可用 setBorder 就地切换（目标页搜索框聚焦时 AccentColor 1.5px）。
class HoverCardFrame : public QFrame
{
    Q_OBJECT

public:
    explicit HoverCardFrame(QWidget *parent = nullptr);

    /// 阴影卡片：radius 为卡片圆角，margin 为四周阴影绘制余量（body 内缩该值）。
    /// background 记角色而不是颜色：绘制时取当前主题色，换主题无需重建控件。
    void setShadowStyle(ThemeColor background, int radius = 12, int margin = 6);

    /// 阴影+描边卡片：阴影语义同 setShadowStyle，另带常驻描边
    /// （卡片交互样式派生样式的边框/描边宽度）。
    void setShadowBorderStyle(ThemeColor background, ThemeColor borderColor,
                              qreal borderWidth = 1.0, int radius = 12, int margin = 6);

    /// 就地切换描边（保留阴影模式）：目标页搜索框聚焦时描边换强调色加粗。
    void setBorder(ThemeColor color, qreal width);

    /// 固定本色的卡片背景（浅绿固定色/浅粉/
    /// 浅黄：已完成/已失败/已搁置的卡片底色，固定色不随主题变化）。
    /// 传无效颜色即恢复按 setShadowStyle/setShadowBorderStyle 记的角色取色。
    void setBodyColor(const QColor &color);

    /// 描边卡片：悬停只加粗描边，不改变颜色。控件四周留 2px 上浮余量，
    /// 保证悬停位移后描边不会被控件矩形裁掉（调用方需把布局间距减去 2*2）。
    void setBorderStyle(ThemeColor background, ThemeColor borderColor,
                        qreal borderWidth = 1.0, int radius = 10);

    /// 同上，但描边用固定色（状态色等语义色，不随主题变化）。
    void setBorderStyle(ThemeColor background, const QColor &borderColor,
                        qreal borderWidth = 1.0, int radius = 10);

    int shadowMargin() const { return m_margin; }

    /// 关闭悬停上浮（默认开启）。这里并非所有阴影卡片都带卡片交互样式的
    /// 位移动画：设置页的白噪音瓦片是普通边框 + 阴影，悬停只改遮罩不位移。
    void setLiftOnHover(bool enabled)
    {
        m_liftOnHover = enabled;
        if (!enabled) {
            m_progress = 0.0; // 关掉时立即落回原位，避免悬停中切换导致卡片停在抬起状态
        }
        update();
    }

    /// 悬停上浮后的卡片本体矩形（相对控件坐标）。子类若要自绘卡片内容，
    /// 用它与背景/描边对齐——上浮在绘制时施加，内容必须跟着一起位移。
    QRectF liftedBodyRect() const;

    /// 把子控件的绘制裁剪到圆角本体上（默认关闭）。
    ///
    /// 用途：卡片里装的是自带不透明背景的输入控件（QTextEdit 等）时，控件矩形是方的，
    /// 会把卡片四角覆盖成直角。开启后先画背景与描边，再按圆角路径裁剪并绘制子控件，
    /// 四角就保持圆角（边框带圆角时子元素天然被圆角裁剪）。
    void setClipToBody(bool enabled)
    {
        m_clipToBody = enabled;
        update();
    }

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void animateTo(bool hovered);
    QRectF bodyRect() const;

    QVariantAnimation *m_animation = nullptr;
    ThemeColor m_background = ThemeColor::None;
    QColor m_backgroundLiteral; // m_background 的角色色被固定本色覆盖（状态色卡片）
    ThemeColor m_borderColor = ThemeColor::None;
    QColor m_borderLiteral; // m_borderColor == None 时使用的固定描边色
    qreal m_borderWidth = 0.0; // 0 = 阴影模式（无描边）
    int m_radius = 12;
    int m_margin = 0;   // 绘制余量：阴影模式为阴影余量，描边模式为 2px 上浮余量
    bool m_shadow = false;
    bool m_liftOnHover = true;
    bool m_clipToBody = false; // 子控件裁剪到圆角本体（见 setClipToBody）
    qreal m_progress = 0.0; // 0 = 常态，1 = 悬停
};

/// 主页按钮：三态阴影按钮。
///
/// 对应 RoundButtonStyle（Circle：重置/播放暂停/停止/白噪音）与
/// 切换按钮Style（圆角：专注/休息、计时/倒计时）：
/// - 常态：10% 阴影（按钮阴影：黑、模糊 8、下移 2；贴图按环形余量截断）
/// - 悬停：阴影加深到 15%，按钮整体 90%/92% 不透明度（边框不透明度）
/// - 按下：阴影消失、整体 80%/85% 不透明度并缩放 0.95/0.97
///
/// 本体（背景/边框/文字/图标）由本类自绘——环形余量在控件矩形内，而 QSS 的
/// background 会铺满整个矩形，无法只画本体；原先页面里驱动配色的 setStyleSheet
/// 改为调用 setBodyColors/setCheckedColors。
class HoverShadowButton : public QPushButton
{
    Q_OBJECT

public:
    enum Shape
    {
        Circle,
        Rounded
    };

    /// ring 为四周阴影绘制余量：圆形按钮 6、圆角按钮 4
    /// （由相邻按钮的最小可视间距反推：可视间距 = 布局间距 + 两侧 ring）。
    HoverShadowButton(Shape shape, int ring, QWidget *parent = nullptr);

    /// 圆形按钮的本体直径（控件整体尺寸 = 直径 + 2*ring）。
    void setBodySize(int side);

    /// 常态外观：背景、边框（ThemeColor::None = 无边框）、文字色。
    /// 背景与文字记角色，绘制时取当前主题色（换主题无需重建控件）；
    /// 边框可传固定色（状态按钮的固定描边）。
    void setBodyColors(ThemeColor background, ThemeColor border, ThemeColor text);
    void setBodyColors(ThemeColor background, const QColor &border, ThemeColor text);
    /// 激活（checked）外观：背景与文字色（切换按钮激活实色白字）。
    /// 传固定色（玫红/翠绿/蓝等语义色）时换主题不变。
    void setCheckedColors(const QColor &background, const QColor &text);

protected:
    void paintEvent(QPaintEvent *event) override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

private:
    Shape m_shape;
    int m_ring = 6;
    int m_radius = 16;   // 圆角的本体圆角（切换按钮样式圆角 16）
    int m_bodySide = 44; // Circle 的本体直径
    ThemeColor m_background = ThemeColor::None;
    ThemeColor m_borderRole = ThemeColor::None;
    QColor m_border;   // 固定描边色（m_borderRole == None 时使用）
    ThemeColor m_text = ThemeColor::None;
    QColor m_checkedBackground;
    QColor m_checkedText;
    QFont m_contentFont;
};

/// 图标/文字按钮：悬停放大 1.05（0.1s），交互按钮。
///
/// 缩放通过 paintEvent 里的变换实现（文字与图标围绕中心放大，背景与描边按原尺寸绘制），
/// 而不是 QGraphicsEffect：带特效的控件在 QWidget::render() 离屏渲染时整个不会被绘制
/// （grabFull 截图路径会丢失按钮），且每次重绘多一层离屏拷贝。
/// 背景不参与缩放是因为 Qt 只能在自己的矩形内绘制，整体放大 1.05 会把圆角裁成直角。
class HoverScaleButton : public QPushButton
{
    Q_OBJECT
    Q_PROPERTY(qreal hoverScale READ hoverScale WRITE setHoverScale)

public:
    explicit HoverScaleButton(QWidget *parent = nullptr);

    /// 悬停放大的目标倍数（默认 1.05，对应页面级交互按钮；
    /// 目标卡片的同名样式是 1.08，构造后设置）。
    void setHoverTarget(qreal scale) { m_target = scale; }

    qreal hoverScale() const { return m_scale; }
    void setHoverScale(qreal scale);

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void animateTo(qreal target, int durationMs);

    QVariantAnimation *m_animation = nullptr;
    qreal m_scale = 1.0;
    qreal m_target = 1.05;
};

/// 长按状态按钮：在 HoverScaleButton 之上叠加长按进度覆盖层（目标卡片
/// 状态按钮模板的进度覆盖层/进度轨道/进度填充：全按钮 6% 白纱 +
/// 13% 深色轨道 + 白色渐变自左向右扫过，进度 0~1，松开/触发后归零）。
class LongPressButton : public HoverScaleButton
{
    Q_OBJECT

public:
    explicit LongPressButton(QWidget *parent = nullptr)
        : HoverScaleButton(parent)
    {
    }

    void setPressProgress(qreal progress)
    {
        if (qFuzzyCompare(m_pressProgress, progress)) {
            return;
        }
        m_pressProgress = progress;
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    qreal m_pressProgress = 0.0;
};

/// 细滚动条：槽位固定 10px，滑块常态 6px（贴右缘）、悬停/拖动加宽到 10px（对应
/// 细滚动条的 6→10 悬停加宽）。滑块自绘（比例长度、主题色），不用
/// QSS ::handle——给 handle 设 margin 会让 Qt 按盒子模型取几何，滑块失去比例。
/// 差异说明：配合 QScrollArea 的 ScrollBarAlwaysOn 常驻占用滚动槽——滚动条
/// 出现与否、悬停与否都不改变布局，页面内容位置恒定（自动列在滚动条
/// 出现/悬停加宽时会平移内容；无可滚动内容时槽位透明不可见）。
class ThinScrollBar : public QScrollBar
{
    Q_OBJECT

public:
    explicit ThinScrollBar(Qt::Orientation orientation, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    bool m_barHover = false;
};

} // namespace jiwei
