#include "Theme.h"

#include <QApplication>
#include <QGuiApplication>
#include <QHash>
#include <QPalette>
#include <QPointer>
#include <QStyle>
#include <QSet>
#include <QStyleHints>
#include <QToolTip>

#include <dwmapi.h>
#include <winuser.h>

// 这两个 DWM 属性常量只在较新的 Windows SDK dwmapi.h 中定义（MinGW-w64 头文件没有），
// 按 Windows SDK 的定义值兜底补齐；系统不支持该属性时调用会静默失败，无副作用。
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
// Windows 10 1809 引入时为 19，20H1 起为 20
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
// Windows 11 引入（DWM_WINDOW_CORNER_PREFERENCE）
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

namespace jiwei
{
namespace
{
Theme s_current = Theme::lightTheme();
bool s_isDark = false;

// 标题栏暗色跟随的窗口表。键是裸指针、值用 QPointer 兜住"还没走到 destroyed 就被别处
// 引用"的那一瞬；窗口销毁时由 destroyed 当场移除（见 registerThemeWindow）。
// 旧实现是 QList<QPointer<QWidget>>，只进不出：窗口关掉后条目一直留着，换主题时
// 还要扫一遍空指针。
QHash<QWidget *, QPointer<QWidget>> s_themeWindows;

// 主题变化后需要重新取色的回调（图标位图、自绘缓存）。
//
// **按 owner 索引**：登记是 O(1)，同一 owner 重复登记覆盖；owner 销毁时由 destroyed
// 当场移除，表不随"建过多少控件"增长（行池会复用/退役，登记表以前只进不出）。
// 键用裸指针（哈希/比较不会碰对象），回调执行前再用快照里的 QPointer 判活——见
// runThemeRefreshers。
QHash<QObject *, std::function<void()>> s_refreshers;

// 主题色字段清单（顺序即替换优先级：两个字段同值时以先出现的为准，
// 例如浅色主题里 hoverColor 与 secondaryBackground 都是 #F3F4F6）。
QColor Theme::*const kColorFields[] = {
    &Theme::background,     &Theme::cardBackground, &Theme::textPrimary,
    &Theme::textSecondary,  &Theme::textTertiary,   &Theme::mutedText,     &Theme::borderColor,
    &Theme::accentColor,    &Theme::accentColorHover, &Theme::hoverColor,
    &Theme::secondaryBackground, &Theme::secondaryText,
    // 语义色也要进清单：默认明暗同值（old == new，替换时自动跳过），
    // 一旦将来在某个主题里单独改了值，切换时就能跟着重染。
    &Theme::statusBlue,     &Theme::statusGreen,    &Theme::statusRed,     &Theme::statusOrange,
    &Theme::orange,         &Theme::purple,         &Theme::violet,         &Theme::teal,          &Theme::pink,
    &Theme::indigo,         &Theme::deepGreen,      &Theme::deepRed,       &Theme::changePositive,
    &Theme::gold,           &Theme::rose,
    &Theme::gray100,        &Theme::gray300,        &Theme::gray400,       &Theme::gray500,
    &Theme::gray600,        &Theme::gray900,        &Theme::buttonBorder,
    &Theme::numberBox,      &Theme::numberInk,
    &Theme::heatmapCell,    &Theme::heatmapLabel,
    &Theme::scrollThumb,    &Theme::scrollThumbHover, &Theme::scrollArrow,
};

// 语义色（状态色/图表色/固定灰阶）：集中一处，改色只改这里。
// 想让某个语义色跟随主题，把它的赋值换成对应主题字段即可（例如 statusBlue = t.accentColor）。
void applySemanticColors(Theme &t, bool dark)
{
    t.statusBlue = QColor(0x3B, 0x82, 0xF6);
    t.statusGreen = QColor(0x10, 0xB9, 0x81);
    t.statusRed = QColor(0xEF, 0x44, 0x44);
    t.statusOrange = QColor(0xF5, 0x9E, 0x0B);
    t.orange = QColor(0xF9, 0x73, 0x16);
    t.purple = QColor(0x7C, 0x3A, 0xED);
    t.violet = QColor(0x8B, 0x5C, 0xF6);
    t.teal = QColor(0x14, 0xB8, 0xA6);
    t.pink = QColor(0xEC, 0x48, 0x99);
    t.indigo = QColor(0x63, 0x66, 0xF1);
    t.deepGreen = QColor(0x0D, 0xA2, 0x71);
    t.deepRed = QColor(0xDC, 0x26, 0x26);
    t.changePositive = QColor(0x05, 0x96, 0x69);
    t.gold = QColor(0xFF, 0xD7, 0x00);
    t.rose = QColor(0xF4, 0x3F, 0x5E);
    t.gray100 = QColor(0xF3, 0xF4, 0xF6);
    t.gray300 = QColor(0xD1, 0xD5, 0xDB);
    t.gray400 = QColor(0x9C, 0xA3, 0xAF);
    t.gray500 = QColor(0x6B, 0x72, 0x80);
    t.gray600 = QColor(0x4B, 0x55, 0x63);
    t.gray900 = QColor(0x11, 0x18, 0x27);
    t.buttonBorder = QColor(0xAB, 0xAD, 0xB3);
    // 数字盒（计时器页的时/分/秒数字）：两套主题都写死浅底 #F3F4F6 + 深字 #111827，
    // 这里按需求在暗色主题下反转——深底 + 白字。底用暗色卡片色而不是纯黑，否则在同样
    // 纯黑的页面底色上盒子会"消失"。
    t.numberBox = dark ? QColor(0x1C, 0x1C, 0x1E) : QColor(0xF3, 0xF4, 0xF6);
    t.numberInk = dark ? QColor(0xFF, 0xFF, 0xFF) : QColor(0x11, 0x18, 0x27);
    // 热力图：深色主题是"深卡片 + 浅格子"（观感好，保持不变）；浅色主题做同样的
    // 明暗反转——"白卡片 + 深格子"，即把深色主题的卡片底色拿来当浅色主题的格子底色。
    // 格内活动色（橙/青绿）与强度渐变都从格子底色起算，所以整条色阶会跟着倒过来。
    t.heatmapCell = dark ? QColor(0xF3, 0xF4, 0xF6) : QColor(0x1C, 0x1C, 0x1E);
    t.heatmapLabel = QColor(0x9C, 0xA3, 0xAF);
    // 滚动条滑块按明暗给两档（细滚动条的观感）
    t.scrollThumb = dark ? QColor(0x5A, 0x5A, 0x5E) : QColor(0xCD, 0xCD, 0xCD);
    t.scrollThumbHover = dark ? QColor(0x74, 0x74, 0x78) : QColor(0xB4, 0xB4, 0xB4);
    // 数字控件上下箭头：是固定 #6B7280、按钮 0.3 × 图标 0.3 ≈ 9% 透明度，而箭头画在
    // 数字盒**外面**（落在页面底色上）。浅色底 #F9FAFB 上 9% 的深灰还看得见；暗色主题页面
    // 底色是纯黑，9% 深灰实测只有 (10,10,12)，等于看不见。暗色下换成更亮的灰并提高不透明度，
    // 保持"若隐若现但看得见"。要调轻重只改这两个值。
    t.scrollArrow = dark ? QColor(0x8E, 0x8E, 0x93, 77) : QColor(0x6B, 0x72, 0x80, 23);
}

// 旧主题色 → 新主题色的替换表（按字段顺序，同值以先出现的字段为准）。
QVector<QPair<QString, QString>> colorSubstitutions(const Theme &from, const Theme &to)
{
    QVector<QPair<QString, QString>> pairs;
    for (QColor Theme::*field : kColorFields) {
        const QString oldName = (from.*field).name();
        const QString newName = (to.*field).name();
        if (oldName == newName) {
            continue;
        }
        bool taken = false;
        for (const auto &pair : pairs) {
            if (pair.first == oldName) {
                taken = true;
                break;
            }
        }
        if (!taken) {
            pairs.append({oldName, newName});
        }
    }
    return pairs;
}

// 遍历控件树，把样式表里写死的旧主题色换成新主题对应色。
// 样式表里的非主题色（状态绿/红/橙、金色目标名、数字盒固定底色等）不含在替换表里，原样保留。
// 这样换主题只需要重刷样式表，控件不重建（重新求值）。
//
// **每个控件每次换主题只能替换一遍。** 带 owner 的窗口（图片查看窗、视频播放窗、各种对话框
// 都是 `new XWindow(parent)` 建出来的）同时满足两件事：它自己是顶层窗口（在
// `topLevelWidgets()` 里），又仍是父窗口控件树里的一个孩子（在父窗口的 `findChildren()` 里）。
// 按"顶层窗口 + 各自的孩子"遍历会把这种窗口访问两遍，第二遍拿第一遍的**新色**当旧色再换一次：
// 浅色主题里 `heatmapCell` 是 `#1c1c1e`，它正好等于暗色的 `cardBackground`，于是
// `#ffffff → #1c1c1e → #f3f4f6`——暗色下工具条/控件条变成浅灰，看着像"这扇窗没跟着换主题"。
// 反向（暗→浅）同理：`#ffffff` 在暗色里是 `textPrimary`，第二遍会把它换成 `#111827`。
// 这里用一张已访问表钉住"一遍"。
void retintWidgetStyles(const QVector<QPair<QString, QString>> &pairs)
{
    if (pairs.isEmpty()) {
        return;
    }
    QSet<QWidget *> visited;
    const auto retint = [&pairs, &visited](QWidget *widget) {
        if (widget == nullptr || visited.contains(widget)) {
            return;
        }
        visited.insert(widget);
        // 固定色控件（写死的语义色/强调色）不参与替换
        if (widget->property("fixedThemeColors").toBool()) {
            return;
        }
        const QString sheet = widget->styleSheet();
        if (sheet.isEmpty()) {
            return;
        }
        // 必须"同时"替换：逐条顺序替换时，前一条产生的新色会被后一条当成旧色再换一次
        // （深→浅时卡片底色先变成 #FFFFFF，紧接着被 textPrimary 的 #FFFFFF→#111827
        //  规则吃掉，页面就出现近黑方块）。先用占位符把旧色全部摘出来，再统一写回新色。
        QString updated = sheet;
        for (int i = 0; i < pairs.size(); ++i) {
            updated.replace(pairs.at(i).first, QStringLiteral("\x01%1\x02").arg(i),
                            Qt::CaseInsensitive);
        }
        for (int i = 0; i < pairs.size(); ++i) {
            updated.replace(QStringLiteral("\x01%1\x02").arg(i), pairs.at(i).second);
        }
        if (updated != sheet) {
            widget->setStyleSheet(updated);
        }
    };
    for (QWidget *top : QApplication::topLevelWidgets()) {
        retint(top);
        for (QWidget *child : top->findChildren<QWidget *>()) {
            retint(child);
        }
    }
}

void runThemeRefreshers()
{
    // 先拍一份 owner 快照再调：回调里可能登记新 owner（QHash 会重新哈希，直接拿迭代器
    // 遍历会失效），也可能销毁别的 owner（destroyed 已把它移出表，这里要跳过它、不再
    // 碰它的回调）。快照用 QPointer：地址被复用时"这一个是新建的对象"也不会被当成本轮
    // 该调的那一条。
    QVector<QPointer<QObject>> owners;
    owners.reserve(s_refreshers.size());
    for (auto it = s_refreshers.cbegin(); it != s_refreshers.cend(); ++it) {
        owners.append(QPointer<QObject>(it.key()));
    }

    for (const QPointer<QObject> &owner : std::as_const(owners)) {
        if (owner.isNull()) {
            continue; // 被前一个回调销毁：destroyed 已经移除，不碰它
        }
        const auto it = s_refreshers.constFind(owner.data());
        if (it == s_refreshers.cend()) {
            continue; // 回调里自己注销/换了登记：这一刻表里已经没有它
        }
        // 复制一份再调用：回调里对同一 owner 重新登记会覆盖表里那个 std::function，
        // 正在执行的那一份不能正好是它（覆盖/析构发生在调用栈里面）。
        const std::function<void()> refresh = it.value();
        if (refresh) {
            refresh();
        }
    }
}

// 应用级样式表里的 palette(...) 是在 polish 时求值的：换了 QPalette 之后必须让用到这些
// 规则的控件重新 polish 一次，否则它们会停在旧配色（实测导航栏、目标页标签/小按钮/搜索框
// 会保持上一个主题）。只重刷这些具名控件，代价远低于重设整张应用级样式表。
void repolishPaletteStyledWidgets()
{
    static const QStringList names = {
        QStringLiteral("navRail"),      QStringLiteral("navButton"),
        QStringLiteral("pageHint"),     QStringLiteral("goalTitle"),
        QStringLiteral("goalDuration"), QStringLiteral("goalParentRef"),
        QStringLiteral("smallButton"),  QStringLiteral("searchEdit"),
    };
    const QWidgetList widgets = QApplication::allWidgets();
    for (QWidget *widget : widgets) {
        if (widget != nullptr && names.contains(widget->objectName())) {
            widget->style()->unpolish(widget);
            widget->style()->polish(widget);
        }
    }
}

QPalette buildPalette(const Theme &t){
    QPalette pal;
    pal.setColor(QPalette::Window, t.background);
    pal.setColor(QPalette::WindowText, t.textPrimary);
    pal.setColor(QPalette::Base, t.cardBackground);
    pal.setColor(QPalette::AlternateBase, t.secondaryBackground);
    pal.setColor(QPalette::Text, t.textPrimary);
    pal.setColor(QPalette::Button, t.cardBackground);
    pal.setColor(QPalette::ButtonText, t.textPrimary);
    pal.setColor(QPalette::ToolTipBase, t.cardBackground);
    pal.setColor(QPalette::ToolTipText, t.textPrimary);
    pal.setColor(QPalette::Highlight, t.accentColor);
    pal.setColor(QPalette::HighlightedText, QColor(255, 255, 255));
    pal.setColor(QPalette::PlaceholderText, t.textTertiary);
    pal.setColor(QPalette::Disabled, QPalette::Text, t.textTertiary);
    pal.setColor(QPalette::Disabled, QPalette::WindowText, t.textTertiary);
    pal.setColor(QPalette::Disabled, QPalette::Button, t.secondaryBackground);
    // 下面三个角色本应用没用到，专门用来给"应用级样式表"里的 palette(...) 引用取色
    // （见 navStyleSheet）：这样换主题只改 QPalette（几乎零成本），不必重设样式表——
    // 重设应用级样式表会让 Qt 给整棵控件树重新求值一次，实测约 55ms，正是"卡顿"的来源。
    pal.setColor(QPalette::Link, t.textSecondary);       // textSecondary
    pal.setColor(QPalette::BrightText, t.hoverColor);    // hoverColor
    pal.setColor(QPalette::Mid, t.borderColor);          // borderColor
    return pal;
}

// 应用级样式表：颜色一律写成 palette(角色)，因此文本内容是常量——
// 换主题时只需要更新 QPalette，这张表不用重设（重设会触发全树重新求值）。
QString appStyleSheet()
{
    // 左侧导航栏 + 目标页组件（各页样式）
    return QStringLiteral(
                "QWidget#navRail { background-color: palette(window);"
                "  border-right: 1px solid palette(mid); }"
                "QPushButton#navButton { background-color: transparent; border: none;"
                "  border-radius: 16px; }"
                "QPushButton#navButton:checked { background-color: palette(highlight); }"
                "QLabel#pageHint { color: palette(placeholder-text); font-size: 15px;"
                "  background-color: transparent; }"
                // 目标页卡片/统计页卡片（goalCard 等）不走样式表：背景、描边与阴影由
                // HoverCardFrame 自绘，悬停时才能在不重排、不建离屏图层的前提下改变外观
                // （见 HoverEffects.h）
                "QLabel#goalTitle { color: palette(window-text); font-size: 15px; font-weight: 600;"
                "  background-color: transparent; border: none; }"
                "QLabel#goalDuration { color: palette(link); font-size: 12px;"
                "  background-color: transparent; border: none; }"
                "QLabel#goalParentRef { color: palette(placeholder-text); font-size: 11px;"
                "  background-color: transparent; border: none; }"
                "QPushButton#smallButton { background-color: palette(alternate-base); border: none;"
                "  border-radius: 6px; color: palette(link); font-size: 12px; padding: 4px 10px; }"
                "QPushButton#smallButton:hover { background-color: palette(bright-text); }"
                "QPushButton#smallButton:checked { background-color: palette(highlight); color: white; }"
                "QLineEdit#searchEdit { background-color: palette(base);"
                "  border: 1px solid palette(mid); border-radius: 8px;"
                "  color: palette(window-text); padding: 6px 10px; }"
                "QScrollArea { background-color: transparent; border: none; }"
                // 注意：滚动区的内容列**不要**再做成透明底。Qt 只在"内容控件铺满自己整块
                // 矩形且不透明"时才允许滚动时搬移缓存，透明底会让每一步滚动退化成重画整页。
                // 目标页与目标详情页的内容列因此都改用 ScrollSurface（自带页面底色 +
                // WA_OpaquePaintEvent，见 controls/ScrollSurface.h），这里不再给
                // scrollContent 这个对象名加透明规则——加了会把那边的优化悄悄抵消掉。
                // 透明容器标记（Theme::setTransparentBackground）：属性选择器只命中
                // 标记过的控件，不会像无选择器规则那样传播到子控件
                "QWidget[transparentBg=\"true\"] { background-color: transparent; }");
}
} // namespace

Theme Theme::lightTheme()
{
    Theme t;
    t.background = QColor(0xF9, 0xFA, 0xFB);
    t.cardBackground = QColor(0xFF, 0xFF, 0xFF);
    t.textPrimary = QColor(0x11, 0x18, 0x27);
    t.textSecondary = QColor(0x37, 0x41, 0x51);
    t.textTertiary = QColor(0x6B, 0x72, 0x80);
    t.mutedText = QColor(0x6E, 0x76, 0x84);
    t.borderColor = QColor(0xE5, 0xE7, 0xEB);
    t.accentColor = QColor(0x3B, 0x82, 0xF6);
    t.accentColorHover = QColor(0x25, 0x63, 0xEB);
    t.hoverColor = QColor(0xF3, 0xF4, 0xF6);
    t.secondaryBackground = QColor(0xF3, 0xF4, 0xF6);
    t.secondaryText = QColor(0x4B, 0x55, 0x63);
    applySemanticColors(t, false);
    return t;
}

Theme Theme::darkTheme()
{
    Theme t;
    t.background = QColor(0x00, 0x00, 0x00);
    t.cardBackground = QColor(0x1C, 0x1C, 0x1E);
    t.textPrimary = QColor(0xFF, 0xFF, 0xFF);
    t.textSecondary = QColor(0x8E, 0x8E, 0x93);
    t.textTertiary = QColor(0x63, 0x63, 0x66);
    t.mutedText = QColor(0x9A, 0x9A, 0xA0);
    t.borderColor = QColor(0x38, 0x38, 0x3A);
    t.accentColor = QColor(0x0A, 0x84, 0xFF);
    t.accentColorHover = QColor(0x00, 0x6F, 0xFF);
    t.hoverColor = QColor(0x3A, 0x3A, 0x3C);
    t.secondaryBackground = QColor(0x2D, 0x2D, 0x30);
    t.secondaryText = QColor(0xB4, 0xB4, 0xB9);
    applySemanticColors(t, true);
    return t;
}

const Theme &Theme::current() { return s_current; }

bool Theme::isDark() { return s_isDark; }

QColor Theme::color(ThemeColor role)
{
    switch (role) {
    case ThemeColor::None:
        return QColor();
    case ThemeColor::Background:
        return s_current.background;
    case ThemeColor::CardBackground:
        return s_current.cardBackground;
    case ThemeColor::TextPrimary:
        return s_current.textPrimary;
    case ThemeColor::TextSecondary:
        return s_current.textSecondary;
    case ThemeColor::TextTertiary:
        return s_current.textTertiary;
    case ThemeColor::MutedText:
        return s_current.mutedText;
    case ThemeColor::BorderColor:
        return s_current.borderColor;
    case ThemeColor::AccentColor:
        return s_current.accentColor;
    case ThemeColor::AccentColorHover:
        return s_current.accentColorHover;
    case ThemeColor::HoverColor:
        return s_current.hoverColor;
    case ThemeColor::SecondaryBackground:
        return s_current.secondaryBackground;
    case ThemeColor::SecondaryText:
        return s_current.secondaryText;
    case ThemeColor::StatusBlue:
        return s_current.statusBlue;
    case ThemeColor::StatusGreen:
        return s_current.statusGreen;
    case ThemeColor::StatusRed:
        return s_current.statusRed;
    case ThemeColor::StatusOrange:
        return s_current.statusOrange;
    case ThemeColor::Orange:
        return s_current.orange;
    case ThemeColor::Purple:
        return s_current.purple;
    case ThemeColor::Violet:
        return s_current.violet;
    case ThemeColor::Teal:
        return s_current.teal;
    case ThemeColor::Pink:
        return s_current.pink;
    case ThemeColor::Indigo:
        return s_current.indigo;
    case ThemeColor::DeepGreen:
        return s_current.deepGreen;
    case ThemeColor::DeepRed:
        return s_current.deepRed;
    case ThemeColor::ChangePositive:
        return s_current.changePositive;
    case ThemeColor::Gold:
        return s_current.gold;
    case ThemeColor::Rose:
        return s_current.rose;
    case ThemeColor::Gray100:
        return s_current.gray100;
    case ThemeColor::Gray300:
        return s_current.gray300;
    case ThemeColor::Gray400:
        return s_current.gray400;
    case ThemeColor::Gray500:
        return s_current.gray500;
    case ThemeColor::Gray600:
        return s_current.gray600;
    case ThemeColor::Gray900:
        return s_current.gray900;
    case ThemeColor::ButtonBorder:
        return s_current.buttonBorder;
    case ThemeColor::NumberBox:
        return s_current.numberBox;
    case ThemeColor::NumberInk:
        return s_current.numberInk;
    case ThemeColor::HeatmapCell:
        return s_current.heatmapCell;
    case ThemeColor::HeatmapLabel:
        return s_current.heatmapLabel;
    case ThemeColor::ScrollArrow:
        return s_current.scrollArrow;
    case ThemeColor::ScrollThumb:
        return s_current.scrollThumb;
    case ThemeColor::ScrollThumbHover:
        return s_current.scrollThumbHover;
    }
    return QColor();
}

void Theme::onThemeChanged(QObject *owner, const std::function<void()> &refresh)
{
    if (owner == nullptr) {
        return;
    }
    const auto existing = s_refreshers.find(owner);
    if (existing != s_refreshers.end()) {
        existing.value() = refresh; // 同一控件重复登记：覆盖（保留最新状态的回调）
        return;
    }
    s_refreshers.insert(owner, refresh);
    // 登记与注销同一条路径：owner 一销毁就把自己从表里拿走，调用方不用记得反注册。
    // 这里只把指针当键用（哈希/比较都不解引用），destroyed 之后不会再碰 owner。
    QObject::connect(owner, &QObject::destroyed, owner, [owner]() {
        s_refreshers.remove(owner);
    });
}

int Theme::debugRefresherCount() { return int(s_refreshers.size()); }

int Theme::debugThemeWindowCount() { return int(s_themeWindows.size()); }

void Theme::apply(bool dark)
{
    const Theme previous = s_current;
    s_isDark = dark;
    s_current = dark ? darkTheme() : lightTheme();

    // Qt 6.5 起 Windows 平台自己按"配色方案"管理标题栏明暗：只调 DwmSetWindowAttribute
    // 会被 QPA 在后续窗体更新时按 QStyleHints 覆盖回系统配色（启动时窗口只画一次看不出问题，
    // 运行中切主题标题栏就不跟着变）。这里把配色方案交给 Qt，标题栏才会即时切换。

    QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark
                                                       : Qt::ColorScheme::Light);

    QApplication::setPalette(buildPalette(s_current));
    // 悬停提示有自己的静态调色板（QToolTip::palette()），它**不跟** QApplication 的调色板走：
    // 不显式同步的话，切到暗色后提示泡仍是启动前那份浅色快照。提示泡的样式继承问题另收在
    // `controls/TooltipStyle.h`。
    QToolTip::setPalette(buildPalette(s_current));
    repolishPaletteStyledWidgets();
    // 应用级样式表内容是常量（颜色走 palette(角色)），只需要设一次；重设会让 Qt 给整棵
    // 控件树重新求值（实测约 55ms），那正是切主题卡顿的主因。
    static QString s_appliedSheet;
    const QString sheet = appStyleSheet();
    if (sheet != s_appliedSheet) {
        qApp->setStyleSheet(sheet);
        s_appliedSheet = sheet;
    }

    // 就地换色：控件样式表里的旧主题色替换掉，自绘控件/图标重新取色。控件不重建，
    // 所以滚动位置、焦点、展开状态、正在进行中的编辑都不会受影响。
    retintWidgetStyles(colorSubstitutions(previous, s_current));
    runThemeRefreshers();

    // 让每个已上屏的窗口整块重画一次。
    //
    // 自绘控件的颜色是在 `paintEvent` 里现取的（主题资源），换主题
    // 只需要重绘——但 Qt 不会替我们保证"每个控件都收到一次重绘"：`QApplication::setPalette`
    // 只把窗口调色板换掉，带 `WA_OpaquePaintEvent` 的滚动内容列（`ScrollSurface`）以及
    // 样式表没变的纯自绘控件会停在旧像素上。实测：时间线窗切主题后，内容区只有登记过
    // `onThemeChanged` 的那几块（标题、筛选按钮）当场变了，其余还是旧底色，滚动一下才
    // 逐步更新；图片查看/视频播放这类开着的小窗同理。这里统一补这一次重绘，自绘控件不必
    // 各自记得登记。`update()` 只是标脏排队，事件循环里每个窗口仍然只重绘一帧。
    //
    // 子控件要逐个标脏，不能只标窗口：透明控件重画时会连带画父级底色，但**不透明**的
    // 兄弟控件（滚动内容列、自绘卡片）只有在自己的区域内被标脏时才会重画。
    const QWidgetList topLevels = QApplication::topLevelWidgets();
    for (QWidget *top : topLevels) {
        if (top == nullptr || !top->isVisible()) {
            continue;
        }
        top->update();
        const QList<QWidget *> children = top->findChildren<QWidget *>();
        for (QWidget *child : children) {
            if (child->isVisible()) {
                child->update();
            }
        }
    }

    for (auto it = s_themeWindows.cbegin(); it != s_themeWindows.cend(); ++it) {
        if (QWidget *window = it.value().data()) {
            setWindowDarkMode(window, dark);
        }
    }
}

void Theme::registerThemeWindow(QWidget *window)
{
    if (window == nullptr) {
        return;
    }
    // 只在该窗口**首次**登记时设置一次标题栏暗色。
    //
    // 为什么不能每次 show 都做（各窗口的 showEvent 都会调到这）：setWindowDarkMode 内部是
    // SetWindowPos(SWP_FRAMECHANGED) + RedrawWindow(RDW_FRAME|RDW_INVALIDATE|RDW_UPDATENOW)，
    // 而 SWP_FRAMECHANGED 会触发一次 WM_NCCALCSIZE 重算非客户区。从托盘恢复主窗口时
    // （最小化 → hide() → show()）此刻 Qt 的边框缓存是失效的，算出来是"没有非客户区"：
    // 标题栏消失、客户区顶到窗口左上角、右下露出一条黑边（宽度正好是边框与标题栏）。
    // 实测：修前 5/5 复现（client=1626x1213 clientOffset=0,0），修后 5/5 正常
    // （client=1600x1142 clientOffset=13,58）。
    //
    // 换主题时的标题栏更新由 Theme::apply 遍历已登记窗口完成，不需要靠重复登记来刷新。
    const auto existing = s_themeWindows.find(window);
    if (existing != s_themeWindows.end()) {
        if (!existing.value().isNull()) {
            return;
        }
        // QPointer 已空但键还在（不应发生：destroyed 会当场移除）。顺手清掉这一条陈旧项，
        // 免得地址恰好被复用后新窗口被误判成"已经登记过"。
        s_themeWindows.erase(existing);
    }
    s_themeWindows.insert(window, QPointer<QWidget>(window));
    // 窗口销毁即出表（QPointer 只是兜底）；register/unregister 的语义保持不变。
    QObject::connect(window, &QObject::destroyed, window, [window]() {
        s_themeWindows.remove(window);
    });
    setWindowDarkMode(window, s_isDark);
}

void Theme::unregisterThemeWindow(QWidget *window) { s_themeWindows.remove(window); }

void Theme::setTransparentBackground(QWidget *widget)
{
    if (widget == nullptr) {
        return;
    }
    widget->setAttribute(Qt::WA_StyledBackground, true);
    widget->setProperty("transparentBg", true);
    // **不在这里逐控件 unpolish/polish**（P1-7）：调用点都是新建或首次装配的控件，Qt 在首次
    // show 时会按应用级样式表自己 polish 一次；换主题由 `Theme::apply()` 重设应用级样式表
    // （并重刷 palette 规则）统一处理。每张卡（连同子容器）各来一次 unpolish+polish，20k
    // 滚动时这笔钱直接落在 build/show 上，而它并没有改变最终样式。
}

void Theme::markFixedColors(QWidget *widget)
{
    if (widget == nullptr) {
        return;
    }
    widget->setProperty("fixedThemeColors", true);
}

void setWindowDarkMode(QWidget *window, bool dark)
{
    if (window == nullptr || !window->testAttribute(Qt::WA_WState_Created)) {
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (hwnd != nullptr) {
        const int value = dark ? 1 : 0;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value));
        // 关掉这个窗口的 DWM 过渡动画：暗色主题下开窗动画会把浅色框架淡入成暗色
        // （实测标题栏亮度 205→36 逐帧衰减约 96ms），就是用户看到的"闪一下"。
        // 客户端区域本来第一帧就是暗的，所以这里只影响非客户区的淡入。
        const BOOL noTransitions = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &noTransitions,
                              sizeof(noTransitions));
        // DWM 缓存了窗口非客户区（标题栏）的位图：只改属性、不重建框架的话，窗口第一次
        // 上屏仍会用旧的浅色框架做开窗动画。SWP_FRAMECHANGED 让系统按新属性重算框架。
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        // 运行中切主题时再主动重绘一次非客户区，保证标题栏立刻变色
        RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
    }
}

void setWindowRoundedCorners(QWidget *window, bool enabled)
{
    if (window == nullptr || !window->testAttribute(Qt::WA_WState_Created)) {
        return;
    }
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (hwnd != nullptr) {
        const int preference = enabled ? 2 /* DWMWCP_ROUND */ : 0 /* DWMWCP_DEFAULT */;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &preference, sizeof(preference));
    }
}

bool eraseWindowBackgroundWithTheme(void *nativeMessage, qintptr *result)
{
    auto *msg = static_cast<MSG *>(nativeMessage);
    if (msg == nullptr) {
        return false;
    }

    // 窗口销毁时清掉"擦过一次"的记录，避免 HWND 复用后新窗口漏掉首帧底色填充
    static QSet<quintptr> s_erasedOnce;
    const quintptr key = reinterpret_cast<quintptr>(msg->hwnd);
    if (msg->message == WM_NCDESTROY) {
        s_erasedOnce.remove(key);
        return false;
    }
    if (msg->message != WM_ERASEBKGND) {
        return false;
    }
    // wParam 就是这次擦除用的 DC；没有它就没法自己填，交回系统处理
    HDC dc = reinterpret_cast<HDC>(msg->wParam);
    if (dc == nullptr) {
        return false;
    }
    RECT rect{};
    if (GetClientRect(msg->hwnd, &rect) == 0) {
        return false;
    }
    // 只有窗口"首次上屏"那一次需要自己填底色：那一次系统会用窗口类默认背景刷
    // （COLOR_WINDOW，浅色系统下是纯白）擦客户区，就是新窗口第一帧的白闪。
    //
    // 之后的 WM_ERASEBKGND 不能再填：实测**拖动窗口每个移动步都会来一次**，且
    // GetUpdateRect 报的是整个客户区（200% DPI 下 1600x1142 全量）。整块刷成底色后
    // 要等下一次 WM_PAINT 才画回内容，呈现出来就是"拖动标题栏时页面一会空白一会显示"。
    // 这里只认领这次擦除（返回已处理）、不写任何像素，客户区保持原内容直到 Qt 绘制。
    if (s_erasedOnce.contains(key)) {
        if (result != nullptr) {
            *result = 1; // 1 = "已擦除"，系统不必再擦
        }
        return true;
    }
    s_erasedOnce.insert(key);

    // 用当前主题底色填：窗口类默认刷子是 COLOR_WINDOW，浅色系统下就是纯白。
    // 画笔每次现建现删——WM_ERASEBKGND 一个窗口一生只来几次，没必要缓存 GDI 对象。
    const QColor &background = s_current.background;
    const COLORREF color = RGB(background.red(), background.green(), background.blue());
    HBRUSH brush = CreateSolidBrush(color);
    if (brush == nullptr) {
        return false;
    }
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
    if (result != nullptr) {
        *result = 1; // 1 = "已擦除"，系统不必再擦
    }
    return true;
}

} // namespace jiwei
