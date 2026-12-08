// 目标对话框**共用的表单控件与配色**（从 pages/goals_dialogs.h 分出来）。
//
// 这些不是"某一扇窗的实现"，而是两扇窗共用的版式语言：
//   - 输入卡样式：圆角 12 输入卡（CardBackground + 1px 边框色 + 投影）
//   - 类型标签：圆角 14 类型标签（悬停放大；选中 2px 描边 + 同色投影）
//   - 胶囊按钮：90x40 / 圆角 10（取消 HoverColor、确定 AccentColor）
//   - 输入框：标题单行、描述/过程/结果多行随内容长高
// 加目标窗与目标详情窗都从这里取控件；改一处版式，两扇窗一起动。
#pragma once

#include "controls/AutoGrowTextEdit.h"
#include "controls/HoverEffects.h"
#include "theme/Theme.h"

#include <QAbstractTextDocumentLayout>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPalette>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QTextEdit>
#include <QVBoxLayout>

#include <cmath>

namespace jiwei
{
// ---- 共用度量（改这里即可整体调整版式数值）----

// 窗口：宽=600 高=820，网格外边距=24（内容布局的外边距=0,0,16,0 见
// kScrollContentRightMargin）。
constexpr int kDialogWidth = 600;
constexpr int kDialogHeight = 820;
constexpr int kDialogMargin = 24;

// 输入卡：圆角=12；四周的投影绘制余量（HoverCardFrame 内缩该值后才是可见本体）。
// 边框内边距=3 在 Qt 这边并入输入控件自身的内边距（见各 create*Edit 的说明）。
constexpr int kInputRadius = 12;
constexpr int kInputShadowMargin = 6;
// 内容列右边距（与统计页/设置页一致；布局外边距=0,0,16,0 的观感）
constexpr int kScrollContentRightMargin = 8;

// 输入框：标题最小高=48；多行最小高=100。标题是固定高度；多行这 100 是**最小**
// 高度，内容更多时输入框（连同输入卡）一起长高，见 GoalMultilineEdit。
// 输入卡的可见本体恰好等于输入框高度（卡片本体 = 输入框 + 四周 kInputShadowMargin 的投影
// 余量，卡片竖直策略为 Minimum，不会被内容列拉高）。
constexpr int kTitleEditHeight = 48;
constexpr int kMultilineEditHeight = 100;
constexpr int kEditPadding = 12; // 输入框四周的 QSS padding（输入框的内边距）
// 输入框内边距（输入框的内边距）：标题只留左右 12，多行四边 12。
// 注意：多行框要按 kEditPadding 反推自身高度（见 GoalMultilineEdit），两处必须一致——
// 改内边距时 kMultilineEditPadding 与 kEditPadding 一起改。
constexpr const char *kTitleEditPadding = "0 12px";
constexpr const char *kMultilineEditPadding = "12px";

// 类型标签：圆角=14、内边距=12,5、圆角胶囊。
constexpr int kTagRadius = 14;
constexpr int kTagHeight = 28; // 5px 上下内边距 + 12px 文字行高
constexpr int kTagSpacing = 8;

// 对话框按钮：90x40、圆角=10、两按钮间距 14。
constexpr int kDialogButtonWidth = 90;
constexpr int kDialogButtonHeight = 40;
constexpr int kDialogButtonSpacing = 14;

/// 交互按钮：悬停放大到 1.05（0.1s）。颜色/圆角仍由 QSS 负责，
/// HoverScaleButton 只把内容（文字）围绕中心放大。
class DialogButton : public HoverScaleButton
{
public:
    explicit DialogButton(const QString &text, QWidget *parent = nullptr)
        : HoverScaleButton(parent)
    {
        setText(text);
        setObjectName(QStringLiteral("DialogButton")); // 样式表选择器（见 applyPillButtonStyle）
        setFixedSize(kDialogButtonWidth, kDialogButtonHeight);
        setCursor(Qt::PointingHandCursor);
    }
};

/// 标签/按钮文字色（自绘文字取的是调色板；必须在 setStyleSheet 之后调用）。
inline void applyTextColor(QPushButton *button, const QColor &foreground)
{
    QPalette palette = button->palette();
    palette.setColor(QPalette::ButtonText, foreground);
    palette.setColor(QPalette::WindowText, foreground);
    button->setPalette(palette);
}

/// 胶囊按钮外观（取消/保存/添加）：纯色底、圆角 10、无描边。
///
/// 文字色必须写进调色板，且必须在设置样式表**之后**：HoverScaleButton 自绘文字时取
/// `option.palette.buttonText()`，而 setStyleSheet 会用样式表重新解析一次控件调色板，
/// 先设的颜色会被覆盖（实测"保存"两个字被染成强调蓝）。
inline void applyPillButtonStyle(QPushButton *button, const QColor &background, const QColor &foreground)
{
    button->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                         " border-radius: 10px; font-size: 14px; }")
                              .arg(background.name()));
    applyTextColor(button, foreground);
}

/// 类型标签的三档配色（三档固定色；明暗两套是写死的
/// 两个色值，因此这里按当前主题取色，换主题时由 onThemeChanged 重新应用）。
struct TagPalette
{
    QColor unselectedBackground; // #0F<颜色> ≈ 6% 不透明度的同色底
    QColor unselectedBorder;     // #30<颜色> ≈ 19% 不透明度的同色描边
    QColor unselectedForeground; // 未选中时的固定文字色（写死 #10B981/#3B82F6/#8B5CF6）
    QColor selectedBackground;
    QColor selectedBorder;
    QColor selectedForeground;
    QColor selectedShadow; // 选中态的 15% 同色投影
};

/// 目标类型标签（边框 + 类型标签样式）：
/// 未选中为 6% 同色底 + 19% 同色描边 + 固定亮色文字，选中为实色标签底 + 2px 描边 + 15% 投影。
class GoalTypeChip : public HoverScaleButton
{
public:
    GoalTypeChip(const QString &text, const TagPalette &palette, QWidget *parent = nullptr)
        : HoverScaleButton(parent)
        , m_palette(palette)
    {
        setText(text);
        setObjectName(QStringLiteral("GoalTypeChip")); // 样式表选择器用（见 applyStyle 的说明）
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(kTagHeight);
        // 类型标签的悬停放大是 1.05 / 0.15s（按钮是 0.1s），目标一致即可
        setHoverTarget(1.05);
        applyStyle();
    }

    void setSelected(bool selected)
    {
        if (m_selected == selected) {
            return;
        }
        m_selected = selected;
        applyStyle();
    }

private:
    void applyStyle()
    {
        const QColor background = m_selected ? m_palette.selectedBackground
                                             : m_palette.unselectedBackground;
        const QColor border = m_selected ? m_palette.selectedBorder : m_palette.unselectedBorder;
        const QColor foreground = m_selected ? m_palette.selectedForeground
                                             : m_palette.unselectedForeground;
        // 选择器用对象名而不是类名：QStyleSheetStyle 的类选择器按 QMetaObject 类名匹配，
        // HoverScaleButton 子类拿不到 "QPushButton" 这条规则（实测背景/边框都不生效）。
        // 颜色写 rgba() 而不是 #AARRGGBB：8 位十六进制在按钮上实测会丢掉 alpha
        // （6% 的淡底被画成实色），rgba() 的 alpha 稳定生效。
        setStyleSheet(QStringLiteral("QPushButton#GoalTypeChip { background-color: rgba(%1,%2,%3,%4);"
                                     " border: %5px solid rgba(%6,%7,%8,%9);"
                                     " border-radius: %10px; padding: 0px 12px;"
                                     " font-size: 12px; font-weight: 600; }")
                          .arg(background.red())
                          .arg(background.green())
                          .arg(background.blue())
                          .arg(QString::number(background.alphaF(), 'f', 4))
                          .arg(m_selected ? 2 : 1)
                          .arg(border.red())
                          .arg(border.green())
                          .arg(border.blue())
                          .arg(QString::number(border.alphaF(), 'f', 4))
                          .arg(kTagRadius));
        // 文字色必须在 setStyleSheet 之后写调色板（见 applyTextColor 的说明）
        applyTextColor(this, foreground);
    }

    TagPalette m_palette;
    bool m_selected = false;
};

/// 三档标签配色（长远/短期/重复）。
inline TagPalette longTermPalette()
{
    TagPalette p;
    p.unselectedForeground = QColor(0x10, 0xB9, 0x81);
    p.selectedShadow = p.unselectedForeground;
    if (Theme::isDark()) {
        p.unselectedBackground = QColor(0x10, 0xB9, 0x81, 0x0F);
        p.unselectedBorder = QColor(0x10, 0xB9, 0x81, 0x30);
        p.selectedBackground = QColor(0x06, 0x4E, 0x3B);
        p.selectedBorder = QColor(0x05, 0x96, 0x69);
        p.selectedForeground = QColor(0x34, 0xD3, 0x99);
    } else {
        p.unselectedBackground = QColor(0x10, 0xB9, 0x81, 0x0F);
        p.unselectedBorder = QColor(0x10, 0xB9, 0x81, 0x30);
        p.selectedBackground = QColor(0xD1, 0xFA, 0xE5);
        p.selectedBorder = QColor(0x10, 0xB9, 0x81);
        p.selectedForeground = QColor(0x05, 0x96, 0x69);
    }
    return p;
}

inline TagPalette shortTermPalette()
{
    TagPalette p;
    p.unselectedForeground = QColor(0x3B, 0x82, 0xF6);
    p.selectedShadow = p.unselectedForeground;
    if (Theme::isDark()) {
        p.unselectedBackground = QColor(0x3B, 0x82, 0xF6, 0x0F);
        p.unselectedBorder = QColor(0x3B, 0x82, 0xF6, 0x30);
        p.selectedBackground = QColor(0x1E, 0x3A, 0x5F);
        p.selectedBorder = QColor(0x25, 0x63, 0xEB);
        p.selectedForeground = QColor(0x60, 0xA5, 0xFA);
    } else {
        p.unselectedBackground = QColor(0x3B, 0x82, 0xF6, 0x0F);
        p.unselectedBorder = QColor(0x3B, 0x82, 0xF6, 0x30);
        p.selectedBackground = QColor(0xDB, 0xEA, 0xFE);
        p.selectedBorder = QColor(0x3B, 0x82, 0xF6);
        p.selectedForeground = QColor(0x25, 0x63, 0xEB);
    }
    return p;
}

inline TagPalette recurringPalette()
{
    TagPalette p;
    p.unselectedForeground = QColor(0x8B, 0x5C, 0xF6);
    p.selectedShadow = p.unselectedForeground;
    if (Theme::isDark()) {
        p.unselectedBackground = QColor(0x8B, 0x5C, 0xF6, 0x0F);
        p.unselectedBorder = QColor(0x8B, 0x5C, 0xF6, 0x30);
        p.selectedBackground = QColor(0x2D, 0x1B, 0x69);
        p.selectedBorder = QColor(0x7C, 0x3A, 0xED);
        p.selectedForeground = QColor(0xA7, 0x8B, 0xFA);
    } else {
        p.unselectedBackground = QColor(0x8B, 0x5C, 0xF6, 0x0F);
        p.unselectedBorder = QColor(0x8B, 0x5C, 0xF6, 0x30);
        p.selectedBackground = QColor(0xED, 0xE9, 0xFE);
        p.selectedBorder = QColor(0x8B, 0x5C, 0xF6);
        p.selectedForeground = QColor(0x7C, 0x3A, 0xED);
    }
    return p;
}

/// 三个类型标签的整行：内含 长远/短期/重复，点选后回调新的类型值。
class GoalTypeSelector : public QWidget
{
public:
    explicit GoalTypeSelector(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        m_chips[0] = new GoalTypeChip(QStringLiteral("长远"), longTermPalette(), this);
        m_chips[1] = new GoalTypeChip(QStringLiteral("短期"), shortTermPalette(), this);
        m_chips[2] = new GoalTypeChip(QStringLiteral("重复"), recurringPalette(), this);
        for (int i = 0; i < 3; ++i) {
            layout->addWidget(m_chips[i]);
            // 设计：前两个标签外边距 0,0,8,0，"重复"不带右边距
            if (i < 2) {
                layout->addSpacing(kTagSpacing);
            }
            connect(m_chips[i], &QPushButton::clicked, this, [this, i]() { setType(i); });
        }
    }

    int goalType() const { return m_type; }

    void setType(int type)
    {
        m_type = type;
        for (int i = 0; i < 3; ++i) {
            m_chips[i]->setSelected(i == type);
        }
    }

private:
    GoalTypeChip *m_chips[3] = {};
    int m_type = 0;
};

/// 输入卡：CardBackground + 1px BorderColor +
/// 圆角 12 + 3px 内缩，悬停投影加深（4%→8%）并上浮 2px。
///
/// 注意控件矩形的分配：HoverCardFrame 的可见本体是控件矩形内缩 margin 后的圆角矩形
/// （给投影留绘制余量），所以本体布局必须从 margin 处起算——直接给 frame 装布局会把
/// 内容顶到控件矩形左上角，视觉上比卡片本体偏出 margin。做法与 ReportsPage 等页面一致。
inline HoverCardFrame *createInputCard(QWidget *parent = nullptr)
{
    auto *card = new HoverCardFrame(parent);
    card->setShadowBorderStyle(ThemeColor::CardBackground, ThemeColor::BorderColor, 1.0,
                               kInputRadius, kInputShadowMargin);
    card->setClipToBody(true); // 输入控件是方角矩形，裁剪到圆角本体内
    // 竖直方向按内容自适应：卡片本体高度 = 输入控件高度（标题固定 48；多行 = 其最小高度，
    // 随文本增长）。若允许伸展，内容列被拉满视口高度时卡片会被撑高（实测 100 → 125）。
    card->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    return card;
}

/// 输入控件的样式与内边距。
///
/// 内边距必须写进样式表的 padding，不能用 setContentsMargins：QTextEdit 的
/// setContentsMargins 会被随后的 setStyleSheet 重新算一遍而失效（实测文本贴到卡片描边上，
/// 左边只剩 0.5px），而 QSS 的 padding 在 Qt 里就是内容矩形内缩，稳定生效。
inline void applyEditStyle(QWidget *edit, const QString &padding)
{
    edit->setStyleSheet(QStringLiteral("background: transparent; border: none; color: %1;"
                                       " padding: %2;")
                            .arg(Theme::color(ThemeColor::TextPrimary).name(), padding));
}

/// 把输入控件装进输入卡。
///
/// 控件矩形的分配：HoverCardFrame 的可见本体是控件矩形内缩 kInputShadowMargin 后的圆角
/// 矩形（该余量是投影的绘制空间），所以内容必须从余量处起算。做法与页面里的阴影卡片一致：
/// 卡片自身不设内边距，宿主控件铺满卡片，并把 kInputShadowMargin 作为内边距——于是输入
/// 控件矩形正好等于卡片本体。边框内边距=3 由输入控件自身的 QSS padding 覆盖，
/// 最终文字离卡片描边约 12px（与内边距=3 + 输入框内边距=12 观感一致）。
inline void wrapInInputCard(HoverCardFrame *card, QWidget *edit, const QString &padding)
{
    auto *host = new QWidget(card);
    host->setObjectName(QStringLiteral("inputCardHost"));
    Theme::setTransparentBackground(host);
    auto *layout = new QVBoxLayout(host);
    layout->setContentsMargins(kInputShadowMargin, kInputShadowMargin, kInputShadowMargin,
                               kInputShadowMargin);
    layout->setSpacing(0);
    layout->addWidget(edit);

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->setSpacing(0);
    cardLayout->addWidget(host);

    // 输入控件与它的视口都透明：底色由输入卡本体提供（否则四角会露出方形白底）
    Theme::setTransparentBackground(edit);
    QPalette palette = edit->palette();
    palette.setColor(QPalette::Base, Qt::transparent);
    palette.setColor(QPalette::Text, Theme::color(ThemeColor::TextPrimary));
    edit->setPalette(palette);
    if (auto *area = qobject_cast<QAbstractScrollArea *>(edit)) {
        Theme::setTransparentBackground(area->viewport());
    }
    applyEditStyle(edit, padding);
}

/// 输入框的单行形态：目标标题输入框（QLineEdit，文字垂直居中）。
///
/// 高度固定 48（见 kTitleEditHeight）：QLineEdit 的 sizeHint 会随文字变化，不固定输入卡
/// 高度会跟着抖动。文字的位置由 QSS 的 `padding: 0 12px` + Qt 原生垂直居中给出
/// （按当前设计内边距=12）。
inline QLineEdit *createTitleEdit(const QString &text, QWidget *parent = nullptr)
{
    auto *edit = new QLineEdit(text, parent);
    edit->setFrame(false);
    edit->setFixedHeight(kTitleEditHeight);
    edit->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    QFont font = edit->font();
    font.setPixelSize(15);
    edit->setFont(font);
    return edit;
}

/// 多行输入框：高度随内容增长（还原 「输入框只写最小高=100 + 外层布局不限高」）。
///
/// 关键在**把高度写进最小高度**，而不是只报 sizeHint：
/// 表单装在 QScrollArea(widgetResizable=true) 里，而 QScrollArea 给内容控件定高用的是
/// "视口高度 expandedTo(内容最小高度)"——它只认最小尺寸，不看 sizeHint。所以仅靠 sizeHint
/// 上报文本高度时，内容列高度被钉死在视口高度上：输入框长到填满视口就再也长不动，多出的
/// 文字被裁掉（实测：描述卡 112 停在 169，12 行文字只显示约 7 行，外层滚动条也永不出现）。
///
/// 改为按"当前宽度下排版文本所需高度"setFixedHeight 之后，最小高度链是：
///   文本变高 → 输入框最小高度 → 输入卡最小高度 → 内容列最小高度
///   → QScrollArea 把内容列撑高 + 细滚动条出现（等价外层滚动区滚动）。
///
/// 但"框长高"只解决了能看到全部内容，没解决**打字时光标跑出视口**：框自己从不滚动
/// （ScrollBarAlwaysOff + 随内容长高），于是 Qt 那条"光标移动 → 滚动容器把它带进视野"
/// 的内建逻辑不会被触发，QScrollArea 也不知道该跟着走。实测连续输入 20 行后光标行落在
/// 视口下方约 300px，滚动条停在 0——继续打字看不见刚输入的字符（用户反馈的现象）。
/// 修法是在定高之后显式 `ensureVisible(cursorRect)`：QScrollArea 会把内容列滚到
/// 刚好露出光标行（不足一屏时不动，所以内容没超视口时行为不变）。
class GoalMultilineEdit : public QTextEdit
{
public:
    GoalMultilineEdit(int minHeight, int verticalPadding, QWidget *parent = nullptr)
        : QTextEdit(parent)
        , m_minHeight(minHeight)
        , m_padding(verticalPadding)
    {
        // 竖直方向由内容决定（min == max == 目标高度），水平仍随卡片铺满
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(m_minHeight);
        // 文档重排（打字/删字/换行/宽度变化）后按新内容重新定高
        QObject::connect(document()->documentLayout(),
                         &QAbstractTextDocumentLayout::documentSizeChanged, this,
                         [this](const QSizeF &) { syncHeight(); });
    }

    QSize minimumSizeHint() const override { return QSize(0, height()); }
    QSize sizeHint() const override { return QSize(qMax(QTextEdit::sizeHint().width(), 1), height()); }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QTextEdit::resizeEvent(event);
        syncHeight(); // 宽度变化会改变换行数，需要的高度随之变化
    }

private:
    /// 按当前排版高度重新定高；高度没变就不动，避免 resize → syncHeight 递归。
    void syncHeight()
    {
        if (m_syncing) {
            return;
        }
        m_syncing = true;
        const int target = qMax(m_minHeight, documentHeight() + 2 * m_padding);
        if (height() != target) {
            setFixedHeight(target);
            // 长高之后把光标带进外层滚动区的视野（滚动到可见）。
            // 实现与踩过的坑见 controls/AutoGrowTextEdit.h。
            ensureCaretVisibleInScrollArea(this);
        }
        m_syncing = false;
    }

    /// 文档按当前视口宽度排版后的高度。QTextEdit 在 WidgetWidth 换行模式下会把文档宽度
    /// 设成视口宽度，所以这个高度就是"实际要显示多少行"（含 padding 之外的全部文本）。
    int documentHeight() const
    {
        const QSizeF size = document()->size();
        return int(std::ceil(size.height()));
    }

    int m_minHeight;
    int m_padding;
    bool m_syncing = false;
};

/// 输入框的多行形态：描述 / 过程分析 / 结果反馈。最小高=100，内容更高时随内容长高。
///
/// 输入框自身不显示滚动条：QTextEdit 自带的是系统样式滚动条，与全应用的 ThinScrollBar
/// 不是一套；框会随内容长高，不需要内部滚动。整条表单超出视口时由外层 QScrollArea 的
/// 细滚动条滚动。
inline QTextEdit *createMultilineEdit(const QString &text, QWidget *parent = nullptr)
{
    auto *edit = new GoalMultilineEdit(kMultilineEditHeight, kEditPadding, parent);
    edit->setAcceptRichText(false);
    edit->setFrameShape(QFrame::NoFrame);
    edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    edit->document()->setDocumentMargin(0);
    // 字体必须先定，再灌文本：文档的高度按字体度量，顺序反了首帧会按旧字体算高
    QFont font = edit->font();
    font.setPixelSize(15);
    edit->setFont(font);
    edit->setText(text);
    return edit;
}

/// 小标题（设计：5px 主题色圆点 + 8px 间距 + 15px 半粗文字 + 右侧撑开）。
inline QWidget *createSectionHeader(const QString &text, QWidget *parent = nullptr)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto *dot = new QWidget(row);
    dot->setFixedSize(5, 5);
    dot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 2px;")
                           .arg(Theme::color(ThemeColor::AccentColor).name()));
    layout->addWidget(dot, 0, Qt::AlignVCenter);

    auto *label = new QLabel(text, row);
    QFont font = label->font();
    font.setPixelSize(15);
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    label->setStyleSheet(QStringLiteral("color: %1;")
                             .arg(Theme::color(ThemeColor::TextPrimary).name()));
    layout->addWidget(label, 0, Qt::AlignVCenter);
    layout->addStretch(1);
    return row;
}

/// 副文本（创建时间 / 累计时长）：13px TextTertiary，顶对齐。
///
/// 不换行（与文本控件默认不换行一致）：开了自动换行后，QLabel 会按
/// "能放下就放"策略优先抢占宽度——同一行里第二个标签（累计时长）被挤到下面并居中，
/// 元信息行直接散架。
inline QLabel *createMetaLabel(const QString &text, QWidget *parent = nullptr)
{
    auto *label = new QLabel(text, parent);
    QFont font = label->font();
    font.setPixelSize(13);
    label->setFont(font);
    label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    label->setStyleSheet(QStringLiteral("color: %1; border: none; background: transparent;")
                             .arg(Theme::color(ThemeColor::TextTertiary).name()));
    return label;
}

// ---- AddGoalWindow（添加目标 / 添加子目标）的版式常量 ----
// 窗口：宽=480 高=440；网格外边距=24；内容布局外边距=0,0,16,0。
constexpr int kAddGoalWidth = 480;
constexpr int kAddGoalHeight = 440;
// 标题行与标题输入卡之间 8（标题行外边距 0,0,0,8）；
// 描述小标题的上下间距 20 / 10（外边距 0,20,0,10）；按钮行上间距 30（外边距 0,30,0,0）。
constexpr int kAddGoalSectionGap = 20;
constexpr int kAddGoalHeaderGap = 10;
constexpr int kAddGoalButtonRowGap = 30;
// 标题输入框的内边距：这里是内边距="12,14,12,14"（详情窗用 0,12）；
// 15px 文字 + 上下 14 = 43，撑在 MinHeight=48 之上，垂直居中后观感一致。
constexpr const char *kAddGoalTitleEditPadding = "14px 12px";
} // namespace jiwei