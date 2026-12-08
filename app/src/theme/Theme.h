// 主题系统：对应早期实现主题管理。
// 色板字段与资源表的资源键一一对应。
#pragma once

#include <QColor>
#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <functional>

class QPalette;
class QObject;

namespace jiwei
{

// 主题色角色。自绘控件不缓存具体颜色而是记角色，绘制时取当前主题色——
// 这样换主题只需要重绘，不需要重建控件（主题资源）。
enum class ThemeColor
{
    None, // 无效色：表示"无边框/无背景"
    Background,
    CardBackground,
    TextPrimary,
    TextSecondary,
    TextTertiary,
    /// 次级信息（板面 meta / 提示 / 计数）：亮色接近 TextTertiary，暗色比 TextTertiary
    /// 亮一档。单列一个角色是为了让主题切换时能被 `Theme::apply` 正确重染——两个值
    /// 刻意与其它角色不相等，避免同值时按先出现的角色替换。
    MutedText,
    BorderColor,
    AccentColor,
    AccentColorHover,
    HoverColor,
    SecondaryBackground,
    SecondaryText,
    // ---- 语义色（明暗默认一致，集中在 Theme::applySemanticColors 定义）----
    StatusBlue,    // 完成一次 / 计时激活 / 图表蓝
    StatusGreen,   // 完成·开始 / 白噪音播放中
    StatusRed,     // 失败 / 危险
    StatusOrange,  // 搁置
    Orange,        // 统计页番茄橙
    Purple,        // 目标类型紫
    Violet,        // 图表紫
    Teal,          // 碎片青绿
    Pink,          // 连续打卡粉
    Indigo,        // 进行目标靛
    DeepGreen,     // 深绿（时间线保存按钮悬停）
    DeepRed,       // 深红（删除按钮悬停）
    ChangePositive,// 同比正向
    Gold,          // 目标名金色
    Rose,          // 专注/工作玫红
    Gray100,       // 嵌入式底色（数字盒、小组件未激活）
    Gray300,       // 小组件悬停
    Gray400,       // 固定次级灰（热力图标签、小组件激活底）
    Gray500,       // 统计页卡片标签灰
    Gray600,       // 导航未选中图标 / 小组件未激活文字
    Gray900,       // 数字盒文字
    NumberBox,     // 数字盒底色（明暗反转：浅色浅灰底/深色字，深色深底/白字）
    NumberInk,     // 数字盒文字色
    HeatmapCell,   // 热力图无活动格（明暗反转：深色主题用浅格，浅色主题用深格）
    HeatmapLabel,  // 热力图星期/月份标签
    ButtonBorder,  // 默认按钮描边
    ScrollArrow,   // 数字控件上下箭头（含透明度，明暗不同）
    ScrollThumb,      // 滚动条滑块（明暗不同）
    ScrollThumbHover,
};

/// 小标签（目标页状态 tab、时间线类型筛选/重置这类 60~108px 的胶囊）统一的文字样式。
///
/// 直接照搬计时器页"计时 / 倒计时"、番茄钟页"专注 / 休息"那排模式按钮（`HoverShadowButton`
/// 存的 `m_contentFont`）：**12px + Medium 字重 + 不做像素提示（PreferNoHinting）**。
/// 用户指名那几个字"很清晰"，要小标签跟着它走。
///
/// 它靠的不是加粗，而是"不提示"：全像素提示会把中文笔画吸附到像素格上，笔宽一会儿 1px
/// 一会儿 2px，边缘看着毛糙；不提示时按真实轮廓抗锯齿，粗细均匀、边缘干净——小字号中文
/// 尤其明显。（这也是当初把 `HoverScaleButton` 静止态从"无提示"改成全提示时漏掉的一层：
/// 那处改的是"按钮文字"，模式按钮走的是自己这份字体，没跟着变。）
inline constexpr int kChipLabelPixelSize = 12;

/// 小标签的字体。**必须走 QFont 而不是 QSS**：QSS 里写了 `font-size`/`font-weight` 会让
/// Qt 重新解析控件字体，把这里的 hintingPreference 丢掉（`HoverShadowButton` 自己存一份
/// `m_contentFont`、而不是写进样式表，就是这个原因）。`HoverScaleButton` 绘制时取 `font()`，
/// 所以设到控件上即可生效。
inline QFont chipLabelFont(const QFont &base)
{
    QFont font = base;
    font.setPixelSize(kChipLabelPixelSize);
    font.setWeight(QFont::Medium);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setStyleStrategy(
        QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
    return font;
}

/// 小标签的 QSS：只给底色/字色/圆角，字号字重交给上面的 chipLabelFont。
///
/// **纯白/纯黑写成 QSS 关键字**：`Theme::apply` 换主题时是把样式表里的 `#rrggbb`
/// 字面量就地替换（见 Theme.cpp 的 retint）。白字若写成 `#ffffff`，它会与浅色主题的
/// `CardBackground`（也是 `#ffffff`）撞值——浅→暗被换成 `#1c1c1e`，深→浅又被换成
/// `#111827`，选中态的白字每次换主题都会变成深字。关键字不参与那次替换。
inline QString chipLabelStyleSheet(const QColor &background, const QColor &foreground,
                                   int radius)
{
    const auto ink = [](const QColor &color) {
        if (color == QColor(Qt::white)) {
            return QStringLiteral("white");
        }
        if (color == QColor(Qt::black)) {
            return QStringLiteral("black");
        }
        return color.name();
    };
    return QStringLiteral("QPushButton { background-color: %1; color: %2; border: none;"
                          " border-radius: %3px; }")
        .arg(ink(background), ink(foreground))
        .arg(radius);
}

struct Theme
{
    QColor background;             // 背景
    QColor cardBackground;         // CardBackground
    QColor textPrimary;            // TextPrimary
    QColor textSecondary;          // TextSecondary
    QColor textTertiary;           // TextTertiary
    QColor mutedText;              // MutedText（暗色下比 TextTertiary 亮一档）
    QColor borderColor;            // BorderColor
    QColor accentColor;            // AccentColor
    QColor accentColorHover;       // AccentColorHover
    QColor hoverColor;             // HoverColor
    QColor secondaryBackground;    // SecondaryBackground
    QColor secondaryText;          // SecondaryText

    // ---- 语义色 ----
    // 界面里所有非主题色（状态色、图表色、固定灰阶）都集中在这里定义，
    // 页面/控件一律通过 ThemeColor 角色取色，不再写死色值：改色只需改
    // Theme::applySemanticColors 一处；想让某个语义色跟随主题（例如让状态蓝
    // 跟着强调色走）也只需在那里改成 t.accentColor。
    QColor statusBlue;   QColor statusGreen;  QColor statusRed;    QColor statusOrange;
    QColor orange;       QColor purple;       QColor violet;       QColor teal;         QColor pink;
    QColor indigo;       QColor deepGreen;    QColor deepRed;      QColor changePositive;
    QColor gold;         QColor rose;
    QColor gray100;      QColor gray300;      QColor gray400;      QColor gray500;
    QColor gray600;      QColor gray900;      QColor buttonBorder;
    QColor numberBox;    QColor numberInk;    // 数字盒底色/文字（明暗反转）
    QColor heatmapCell;  QColor heatmapLabel; // 热力图空格底色/标签
    QColor scrollThumb;  QColor scrollThumbHover;
    QColor scrollArrow;  // 数字控件上下箭头（含透明度）

    static Theme lightTheme();
    static Theme darkTheme();

    // 当前生效主题及明暗状态。
    static const Theme &current();
    static bool isDark();

    // 按角色取当前主题色（ThemeColor::None → 无效色）。
    static QColor color(ThemeColor role);

    // 换主题：更新配色方案/QPalette/应用级 QSS，把各控件样式表里写死的旧主题色就地
    // 换成新主题对应色，通知登记过的自绘控件重新取色，并让所有已上屏的窗口重画一遍
    // （自绘控件不缓存颜色，重画即可，见 apply 里"统一重绘"那一段）。全程不重建控件。
    static void apply(bool dark);

    // 登记"主题变化后需要重新取色"的回调（图标位图、自绘缓存等）。
    // 按 owner 索引：登记 O(1)，同一 owner 重复登记会覆盖；owner 销毁时自动注销
    // （接 QObject::destroyed，调用方不必记得反注册）。
    static void onThemeChanged(QObject *owner, const std::function<void()> &refresh);

    /// 登记表当前条目数（**仅供测试/探针**）：钉住"owner 销毁即移除、表不随控件数增长"。
    static int debugRefresherCount();

    // 标题栏暗色跟随的窗口注册表。
    // 窗口销毁时自动出表；unregister 仍保留给"先于销毁显式退出"的调用方。
    static void registerThemeWindow(QWidget *window);
    static void unregisterThemeWindow(QWidget *window);

    /// 窗口登记表当前条目数（**仅供测试/探针**）。
    static int debugThemeWindowCount();

    // 把容器设为透明背景。
    //
    // 不能用 setStyleSheet("background: transparent;")：无选择器的规则会传播到
    // 全部子控件，把卡片等子控件从应用级样式表拿到的背景色一并覆盖掉
    // （表现为卡片只剩描边、没有白色底）。改为打透明标记 + 应用级属性选择器，
    // 规则只命中该控件本身。
    static void setTransparentBackground(QWidget *widget);

    // 标记该控件的样式表用的是固定色（写死的语义色/强调色，例如统计页的卡片值色
    // #3B82F6、标签灰 #6B7280），换主题时不要重染它——否则会和"直接以目标主题启动"
    // 的结果不一致（写死的颜色恰好等于某个主题色时会被误当成主题色替换）。
    static void markFixedColors(QWidget *widget);
};

// DWM 工具（与主题管理的系统调用对应）。
void setWindowDarkMode(QWidget *window, bool dark);
void setWindowRoundedCorners(QWidget *window, bool enabled);

/// 暗色主题下新窗口"白闪一帧"的修复（给 QWidget::nativeEvent 用）。
///
/// 成因：窗口第一次上屏时，Windows 先用**窗口类默认背景刷**（COLOR_WINDOW，浅色系统下是
/// 纯白）擦一遍客户区，而 Qt 的第一帧绘制要等到下一次事件循环。中间这一帧就是用户看到的
/// "整个窗口先白一下再切成暗色"。这里把这次擦除接管掉，改成用当前主题底色填。
///
/// 用法（在窗口类里覆写 nativeEvent）：
/// @code
/// bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
/// {
///     if (type == QByteArrayLiteral("windows_generic_MSG")
///         && eraseWindowBackgroundWithTheme(message, result)) {
///         return true;
///     }
///     return QDialog::nativeEvent(type, message, result);
/// }
/// @endcode
///
/// @param nativeMessage QWidget::nativeEvent 的 message 参数（仅 windows 平台有效）
/// @param result        QWidget::nativeEvent 的 result 出口（命中时写 1，表示"已擦除"）
/// @return 是否是 WM_ERASEBKGND 且已被本函数处理
bool eraseWindowBackgroundWithTheme(void *nativeMessage, qintptr *result);

} // namespace jiwei
