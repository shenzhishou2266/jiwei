// 弹出菜单面板：目标选择菜单（pages/goals_dialogs.h 的 GoalSelectionMenu）与
// 报表页"排序"下拉共用的外观与窗口处理——两处的底色/描边/圆角因此永远一致。
#pragma once

#include <QFont>
#include <QMenu>
#include <QPainterPath>
#include <QProxyStyle>
#include <QRegion>
#include <QShowEvent>

#include "theme/Theme.h"

namespace jiwei
{

/// 菜单文字的字号与字族（应用样式的 `菜单项`：字号=14）。
///
/// 应用里有两套菜单：MenuPanel（目标选择、卡片右键、报表排序…）与托盘右键菜单。
/// 托盘那份因为要固定浅色、不能直接复用 MenuPanel 的样式表，早前是手写的一套 QSS，
/// **漏了字号**——落到系统默认的 12px，比应用里其它菜单小一号，看着就"细弱"。
/// 把字号/字族提成共用常量，两处不会再各写各的。
inline constexpr int kMenuItemPixelSize = 14;
inline constexpr const char *kMenuFontFamily = "\"Microsoft YaHei UI\", \"Microsoft YaHei\"";

/// 菜单面板的主题化样式：按现行菜单设计逐项实现。
///
/// 设计值：
///   面板：背景=CardBackground，边框=BorderColor，描边宽度=1，
///         内边距=4，最大高=400，圆角 8 + 滚动区
///   菜单项：内边距 16,10,16,10，字号=14，背景透明，
///         整行铺满，无外边距/无圆角，悬停/当前项 → HoverColor
///   分隔线：外边距 8,4，1px BorderColor
/// 即：面板四周留 4px，菜单项占满整行、高亮铺满行宽（不是带外边距的小圆角块）。
///
/// itemPixelSize 默认 14（菜单项的字号）。用作"下拉框"时要传控件自身的
/// 字号：菜单文字与按钮框里的文字同号，观感才是一套控件（报表排序下拉 = 12）。
inline QString menuPanelStyleSheet(int itemPixelSize = kMenuItemPixelSize,
                                   bool submenuArrows = false)
{
    const Theme &t = Theme::current();
    // 大部分面板（目标选择、报表排序）没有子菜单，按早期实现把箭头列收掉；
    // 分析板卡片右键有「类型 / 连线」两个子菜单，要留系统箭头，不然看不出能展开。
    const QString arrowRule = submenuArrows
        ? QString()
        : QStringLiteral("QMenu::right-arrow { image: none; width: 0px; height: 0px; }");
    return QStringLiteral(
               // 菜单：CardBackground + 1px 边框色 + 圆角 8 + 内边距 4
               "QMenu { background-color: %1; color: %2; border: 1px solid %3;"
               " border-radius: 8px; padding: 4px; font-size: %6px;"
               " font-family: %7; }"
               // 菜单项：内边距 16,10,16,10，整行、无外边距、无圆角（按当前设计）
               "QMenu::item { padding: 10px 16px; background: transparent; }"
               "QMenu::item:selected { background-color: %4; }"
               "QMenu::item:disabled { color: %5; }"
               // 可勾选项（报表排序：当前排序项）：与悬停同色，标示当前值
               // （早期实现菜单项无勾选态，这里只在勾选项上生效，不影响目标菜单）
               "QMenu::item:checked { background-color: %4; }"
               // Separator：Margin 8,4 + 1px
               "QMenu::separator { height: 1px; background-color: %3; margin: 4px 8px; }"
               // 菜单项模板的图标列（第 0 列, 宽自适应，共享图标列）在无图标
               // 时宽度为 0；Qt 默认会保留指示器/图标空列，这里一并清零，使文字起始位置
               // 恰为内边距的 16px（按当前设计）。勾选项同样不占列宽。
               "QMenu::indicator { width: 0px; height: 0px; }"
               // 菜单项模板右侧只有 16px 的空列（第 3 列）、不画子菜单箭头：
               // 无子菜单的面板保持原样；分析板那种有子菜单的传 true 保留箭头。
               "%8")
        .arg(t.cardBackground.name(), t.textPrimary.name(), t.borderColor.name(),
             t.hoverColor.name(), t.textTertiary.name())
        .arg(itemPixelSize)
        .arg(QString::fromLatin1(kMenuFontFamily))
        .arg(arrowRule);
}

/// 基础样式显式取 Fusion：Windows 11 平台样式（QWindows11Style）会为菜单预留一圈
/// "投影边距"并在窗口内自绘投影矩形，该矩形被窗口边界裁断后会在圆角面板外侧露出
/// 一截直角（"外层圆角、内层直角"）。Fusion 不画菜单投影，窗口即面板本身；
/// 同时配合 MenuPanel::showEvent 的圆角窗口遮罩，四角完全由样式表
/// border-radius 决定（早期实现面板的圆角=8）。
class MenuPanelProxyStyle : public QProxyStyle
{
public:
    explicit MenuPanelProxyStyle(QObject *parent = nullptr)
        : QProxyStyle(QStringLiteral("Fusion"))
    {
        setParent(parent);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                    const QWidget *widget = nullptr) const override
    {
        // 子菜单与父菜单的叠合量：-16（= 两倍圆角半径，见 GoalSelectionMenu 的拼接说明）。
        // 菜单项右缘≈父面板右缘，取该值使子菜单弹出时即落在叠合位（无跳动）。
        // 无子菜单的面板（报表排序）不受影响。
        if (metric == PM_SubMenuOverlap) {
            return -16;
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

/// 圆角描边面板菜单。
///
/// 阴影取舍：早期实现靠菜单的阴影（模糊半径 8 / 阴影深度 2 /
/// 不透明度 .1）把面板从页面背景里"托"出来。Qt 这边要复刻外投影，必须在弹窗窗口内预留
/// 面板外的余量，而该弹窗在部分环境下窗口透明合成不生效——余量会露出窗口不透明黑底，
/// 表现为菜单外一圈粗黑边（实测用户机器上即如此）。因此放弃外投影，改为
/// "窗口 = 面板 + 原生圆角窗口遮罩"：任何环境下都只有干净的圆角面板与 1px 描边。
class MenuPanel : public QMenu
{
    Q_OBJECT

public:
    // 面板圆角（样式表 border-radius 8）。窗口不设余量：窗口即面板，形状由 showEvent
    // 的窗口遮罩裁成圆角（原生窗口区域，不依赖窗口透明合成）。
    static constexpr int kPanelRadius = 8;

    /// itemPixelSize：菜单文字字号，默认 14（菜单项）。下拉框用自身字号（12），
    /// 菜单与按钮框文字同号。
    explicit MenuPanel(QWidget *parent = nullptr, int itemPixelSize = 14,
                       bool submenuArrows = false)
        : QMenu(parent)
    {
        setStyle(new MenuPanelProxyStyle(this));
        setWindowFlag(Qt::NoDropShadowWindowHint, true);
        // 全像素对齐渲染：中文笔画在小字号下不虚不断（扎实观感）
        QFont menuFont = font();
        menuFont.setHintingPreference(QFont::PreferFullHinting);
        setFont(menuFont);
        setStyleSheet(menuPanelStyleSheet(itemPixelSize, submenuArrows));
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QMenu::showEvent(event);
        // 窗口遮罩 = 面板的圆角矩形：窗口本身就是圆角面板，四角之外不存在任何区域，
        // 因此既不会有黑角、也不会有黑边，且完全不需要窗口透明合成。
        const QRectF panel = QRectF(rect());
        if (panel.width() > 2 * kPanelRadius && panel.height() > 2 * kPanelRadius) {
            QPainterPath path;
            path.addRoundedRect(panel, kPanelRadius, kPanelRadius);
            setMask(QRegion(path.toFillPolygon().toPolygon()));
        }
    }
};

} // namespace jiwei
