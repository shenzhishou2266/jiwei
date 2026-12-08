#include "ReportWindow.h"

#include "controls/HoverEffects.h"
#include "controls/MenuPanel.h"
#include "controls/CalendarDatePicker.h"
#include "core/Guard.h"
#include "durationtext.h"
#include "theme/Theme.h"

#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QFrame>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <cmath>

namespace jiwei
{

namespace
{
// 固定强调色。
const QColor kOrange(0xF9, 0x73, 0x16);
const QColor kBlue(0x3B, 0x82, 0xF6);
const QColor kGreen(0x10, 0xB9, 0x81);
const QColor kTeal(0x14, 0xB8, 0xA6);
const QColor kPurple(0x8B, 0x5C, 0xF6);
const QColor kPink(0xEC, 0x48, 0x99);
const QColor kIndigo(0x63, 0x66, 0xF1);
const QColor kAmber(0xF5, 0x9E, 0x0B);
const QColor kRed(0xEF, 0x44, 0x44);

// 用 palette 着色的标签：目标列表每次筛选/排序都会整列重建，
// QSS 的逐控件解析是重建慢的主因之一，这里全部走 QFont/palette（零解析成本）。
QLabel *paletteLabel(const QString &text, const QColor &color, int pixelSize, bool bold = false)
{
    auto *label = new QLabel(text);
    QFont font = label->font();
    font.setPixelSize(pixelSize);
    font.setBold(bold);
    label->setFont(font);
    QPalette pal = label->palette();
    pal.setColor(QPalette::WindowText, color);
    label->setPalette(pal);
    return label;
}

// 一组值+单位（标签 12 / 值 20 bold 彩色）。
QWidget *statItem(const QString &label, const QString &value, const QColor &color)
{
    auto *item = new QWidget;
    Theme::setTransparentBackground(item);
    auto *layout = new QVBoxLayout(item);
    layout->setContentsMargins(0, 0, 4, 10);
    layout->setSpacing(3);
    auto *valueText = paletteLabel(value, color, 20, true);
    layout->addWidget(paletteLabel(label, Theme::current().textTertiary, 12));
    layout->addWidget(valueText);
    item->setProperty("valueLabel", QVariant::fromValue(static_cast<QObject *>(valueText)));
    return item;
}

QLabel *statItemValue(QWidget *item)
{
    return qobject_cast<QLabel *>(item->property("valueLabel").value<QObject *>());
}

// 阴影卡片的绘制余量与内容内边距（内边距=14）
// 余量 6：阴影在卡外约延续 6~7px（模糊半径 12），上沿完全容得下、下沿尾部略被裁；
// 它同时决定卡片间距（相邻卡片各让出一份：本页两张卡片间距 = 2*6 + 2 = 14px）。
constexpr int kShadowMargin = 6;
constexpr int kCardPadding = 14;

// 排序下拉：本体自绘——圆角 8、悬停/聚焦强调色描边、
// 右侧 8x5 倒三角箭头（QSS 的 border-triangle 在 ::down-arrow 上只会渲染出矩形）。
//
// 弹出列表不用 QComboBox 的原生弹出：它由平台样式的 QComboBoxPrivateContainer 承载，
// 面板四角是方的、1px 描边被平台框架吞掉（实测只有一圈几乎看不见的浅线），
// 与"目标选择"下拉的圆角描边面板完全不是一个观感。这里改为复用同一套 MenuPanel，
// 两处的底色/描边/圆角因此逐像素一致。
class SortComboBox : public QComboBox
{
public:
    using QComboBox::QComboBox;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const Theme &theme = Theme::current();
        const bool highlighted = underMouse() || hasFocus();

        painter.setPen(QPen(highlighted ? theme.accentColor : theme.borderColor, 1));
        painter.setBrush(theme.cardBackground);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);

        QFont textFont = font();
        textFont.setPixelSize(12);
        painter.setFont(textFont);
        painter.setPen(theme.textPrimary);
        painter.drawText(rect().adjusted(8, 0, 26, 0), Qt::AlignVCenter | Qt::AlignLeft,
                         currentText());

        // 倒三角（箭头路径 "M0,3 L3,6 L6,3"，放大 1.33 倍）
        QPainterPath arrow;
        const qreal cx = width() - 14.0;
        const qreal cy = height() / 2.0 + 0.5;
        arrow.moveTo(cx - 4, cy - 1.5);
        arrow.lineTo(cx, cy + 2.5);
        arrow.lineTo(cx + 4, cy - 1.5);
        painter.setPen(QPen(theme.textSecondary, 1.3));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(arrow);
    }

    // 键盘（Alt+↓// F4）与鼠标都走这里：显示同款面板菜单，不建原生弹出容器
    void showPopup() override
    {
        // 与 CustomComboBox 同一条原因：MenuPanel 的 exec 是嵌套事件循环；点控件本身
        // 关菜单时，这次点击可能再回来，旧菜单没返回就开新菜单会看起来“关不掉”。
        if (m_popupShowing) {
            return;
        }
        m_popupShowing = true;

        // 字号 12 = 本控件 paintEvent 里的文字字号：菜单文字与按钮框里的文字同号
        MenuPanel menu(this, 12);
        for (int i = 0; i < count(); ++i) {
            QAction *action = menu.addAction(itemText(i));
            action->setCheckable(true);
            action->setChecked(i == currentIndex()); // 当前排序项以 HoverColor 标出
            action->setData(i);
        }
        // 与原弹出同样的落点：紧贴控件下方 4px；本控件靠右，菜单右缘与控件对齐
        const QPoint below = mapToGlobal(QPoint(0, height() + 4));
        QAction *chosen = menu.exec(
            QPoint(below.x() + width() - menu.sizeHint().width(), below.y()));
        m_popupShowing = false;
        if (chosen == nullptr) {
            m_popupClosedAtMs = QDateTime::currentMSecsSinceEpoch();
        }
        if (chosen != nullptr) {
            setCurrentIndex(chosen->data().toInt()); // 仍走 currentIndexChanged 老路径
        }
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
            showPopup(); // 不再落入 QComboBoxPrivate 的原生弹出流程
            event->accept();
            return;
        }
        QComboBox::mousePressEvent(event);
    }

private:
    bool m_popupShowing = false;
    qint64 m_popupClosedAtMs = 0;
};
} // namespace

// ---- 目标统计条目：单控件自绘 ----
//
// 报表目标条目（标题 + 状态徽章 + 五列统计）。整条只用 1 个控件。
// 内容全部 QPainter 直绘，没有 QLabel/布局：
//   · 每次切换类型都要换掉整列目标，控件数与文本都变。QLabel 走的是
//     QTextDocument（富文本引擎），Debug 构建下每次 setText 约 1ms， 7 条
//     （≈12 个 QLabel/条）就是 100ms+ 的"加载延迟"；QPainter::drawText 直接
//     走字体引擎，写入新数据只是赋值 + update()。
//   · 徽章常显 4 槽位会带来 4 个 QLabel + 4 套 QSS（QSS 解析也是每次重建的成本），
//     自绘后徽章宽度由 QFontMetrics 算出，颜色直接用固定强调色。
// 几何与原先的单元格布局一一对应：内边距 12、标题行与统计行间距 8、统计列间距 12。
// 数值下方留 10（对应 statItem 的 bottom margin）。
class GoalItemCard : public HoverCardFrame
{
public:
    explicit GoalItemCard(QWidget *parent = nullptr)
        : HoverCardFrame(parent)
    {
        // 字体与原先的文本控件一致（paletteLabel 的像素字号 + 字重，
        m_titleFont = font();
        m_titleFont.setPixelSize(14);
        m_titleFont.setWeight(QFont::DemiBold);
        m_badgeFont = font();
        m_badgeFont.setPixelSize(11);
        m_badgeFont.setWeight(QFont::Medium);
        m_labelFont = font();
        m_labelFont.setPixelSize(12);
        m_valueFont = font();
        m_valueFont.setPixelSize(20);
        m_valueFont.setBold(true);

        m_statLabels = {QStringLiteral("番茄钟"), QStringLiteral("专注"),
                        QStringLiteral("时间碎片"), QStringLiteral("碎片时长"),
                        QStringLiteral("总计")};
    }

    /// 写入一条目标统计的全部显示数据（不触发任何布局计算，只需重绘）。
    void setRowData(const QString &title, bool hasBorder, const QColor &borderColor,
                    bool recurringCompletion, int recurringCount, bool completed, bool failed,
                    bool pending, const QString values[5])
    {
        m_title = title;
        m_showRecurring = recurringCompletion;
        m_recurringCount = recurringCount;
        m_completed = completed;
        m_failed = failed;
        m_pending = pending;
        for (int i = 0; i < 5; ++i) {
            m_values[i] = values[i];
        }
        // 状态色（达成/失败等）是固定语义色；常态用主题描边色（换主题跟着变）
        if (hasBorder) {
            setBorderStyle(ThemeColor::CardBackground, borderColor, 2.0, 10);
        } else {
            setBorderStyle(ThemeColor::CardBackground, ThemeColor::BorderColor, 1.0, 10);
        }
    }

    // 高度按旧布局的公式算（QLabel 的高度即 QFontMetrics 行高；数值下方另有
    // statItem 的 10px 底部留白）。宽度交给容器拉伸：条目纵向排列，横向总是铺满。
    QSize sizeHint() const override { return QSize(0, rowHeight()); }

    QSize minimumSizeHint() const override { return QSize(0, rowHeight()); }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        HoverCardFrame::paintEvent(event); // 背景 / 描边 / 悬停上浮

        const Theme &theme = Theme::current();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::TextAntialiasing);

        // 本体已按 setBorderStyle 内缩 2px（上浮余量），内容再内缩 10px 即控件的 12px 内边距
        const QRectF body = liftedBodyRect();
        const QRectF content = body.adjusted(kContentPad, kContentPad, -kContentPad, -kContentPad);

        const QFontMetrics titleMetrics(m_titleFont);
        const QFontMetrics badgeMetrics(m_badgeFont);
        const QFontMetrics labelMetrics(m_labelFont);
        const QFontMetrics valueMetrics(m_valueFont);

        // ---- 标题行：标题左、徽章右，行高取两者较大者 ----
        const qreal titleH = titleMetrics.height();
        const qreal badgeH = badgeMetrics.height() + kBadgePadV * 2;
        const qreal rowH = qMax(titleH, badgeH);

        painter.setFont(m_titleFont);
        painter.setPen(theme.textPrimary);
        painter.drawText(QRectF(content.left(), content.top(), content.width(), rowH),
                         Qt::AlignLeft | Qt::AlignVCenter, m_title);

        // 徽章从右向左排（顺序与原布局一致：重复完成在前、状态在后）
        qreal badgeRight = content.right();
        const auto drawBadge = [&](const QString &text, const QColor &color) {
            const qreal w = badgeMetrics.horizontalAdvance(text) + kBadgePadH * 2;
            const QRectF rect(badgeRight - w, content.top() + (rowH - badgeH) / 2.0, w, badgeH);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawRoundedRect(rect, 4, 4);
            painter.setPen(Qt::white);
            painter.setFont(m_badgeFont);
            painter.drawText(rect, Qt::AlignCenter, text);
            badgeRight -= w + 8; // 徽章间距（原 titleRow spacing 8）
        };
        if (m_completed) {
            drawBadge(QStringLiteral("已达成"), kGreen);
        } else if (m_failed) {
            drawBadge(QStringLiteral("已失败"), kRed);
        } else if (m_pending) {
            drawBadge(QStringLiteral("已搁置"), kAmber);
        }
        if (m_showRecurring) {
            drawBadge(QStringLiteral("完成 %1 次").arg(m_recurringCount), kGreen);
        }

        // ---- 五列统计：标签在上（12 号 tertiary）、数值在下（20 号加粗彩色） ----
        const qreal statsTop = content.top() + rowH + 8; // 与标题行的间距
        const qreal labelH = labelMetrics.height();
        const qreal valueTop = statsTop + labelH + 3; // 单元内间距 3
        const QVector<qreal> widths = columnWidths(content.width(), labelMetrics, valueMetrics);
        qreal x = content.left();
        for (int i = 0; i < 5; ++i) {
            painter.setFont(m_labelFont);
            painter.setPen(theme.textTertiary);
            painter.drawText(QRectF(x, statsTop, widths.at(i), labelH),
                             Qt::AlignLeft | Qt::AlignVCenter, m_statLabels.at(i));

            painter.setFont(m_valueFont);
            painter.setPen(kStatColors[i]);
            painter.drawText(QRectF(x, valueTop, widths.at(i), valueMetrics.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, m_values[i]);
            x += widths.at(i) + kColumnSpacing;
        }
    }

private:
    // 与 HoverCardFrame::setBorderStyle 的 2px 上浮余量配合：10 + 2 = 12px 内边距
    static constexpr qreal kContentPad = 10.0;
    static constexpr qreal kColumnSpacing = 12.0;
    static constexpr qreal kBadgePadH = 6.0;
    static constexpr qreal kBadgePadV = 2.0;

    // 行高： 2 内边距 + 标题行 + 8 + (标签 + 3 + 数值 + 10 底部留白) + 12 内边距
    int rowHeight() const
    {
        const QFontMetrics titleMetrics(m_titleFont);
        const QFontMetrics badgeMetrics(m_badgeFont);
        const QFontMetrics labelMetrics(m_labelFont);
        const QFontMetrics valueMetrics(m_valueFont);
        const qreal rowH = qMax(qreal(titleMetrics.height()),
                                qreal(badgeMetrics.height()) + kBadgePadV * 2);
        const qreal contentH = rowH + 8 + labelMetrics.height() + 3 + valueMetrics.height() + 10;
        return int(std::ceil(contentH)) + int(2 * (kContentPad + 2));
    }

    // 列宽：与 QGridLayout 同规则——先满足各列自然宽（原单元格右侧留 4px），
    // 剩余宽度在 5 列间均分。窗口窄于内容所需宽度时按自然宽绘制（与原先
    // 网格撑开内容后的裁切表现一致，水平滚动条本就是关闭的）。
    QVector<qreal> columnWidths(qreal available, const QFontMetrics &labelMetrics,
                                const QFontMetrics &valueMetrics) const
    {
        QVector<qreal> natural(5);
        qreal total = 0.0;
        for (int i = 0; i < 5; ++i) {
            natural[i] = qMax<qreal>(labelMetrics.horizontalAdvance(m_statLabels.at(i)),
                                     valueMetrics.horizontalAdvance(m_values[i]))
                + 4.0;
            total += natural[i];
        }
        total += kColumnSpacing * 4;

        QVector<qreal> widths = natural;
        const qreal extra = available - total;
        if (extra > 0.0) {
            const qreal share = extra / 5.0;
            for (int i = 0; i < 5; ++i) {
                widths[i] = natural[i] + share;
            }
        }
        return widths;
    }

    static const QColor kStatColors[5];

    QString m_title;
    QString m_values[5];
    QStringList m_statLabels;
    bool m_showRecurring = false;
    int m_recurringCount = 0;
    bool m_completed = false;
    bool m_failed = false;
    bool m_pending = false;
    QFont m_titleFont;
    QFont m_badgeFont;
    QFont m_labelFont;
    QFont m_valueFont;
};

const QColor GoalItemCard::kStatColors[5] = {kOrange, kBlue, kGreen, kTeal, kPurple};

ReportWindow::ReportWindow(ReportReader &reader, QWidget *parent)
    : QWidget(parent)
    , m_reader(reader)
{
    setWindowTitle(QStringLiteral("报表一览"));
    // 显式声明为顶层窗（理由同 TimelineWindow/ImageViewerWindow：带父窗创建时
    // Qt 默认会把它当成父窗里的子控件）
    setWindowFlags(Qt::Window);
    resize(700, 900);
    buildUi();
}

void ReportWindow::buildUi()
{
    const Theme &theme = Theme::current();

    auto *rootLayout = new QVBoxLayout(this);
    // 左右让出卡片阴影余量 kShadowMargin：卡片本体（控件内缩 6px）的可见边缘
    // 精确落在 24px 处；上下不经卡片，保持 24
    rootLayout->setContentsMargins(24 - kShadowMargin, 24, 24 - kShadowMargin, 24);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    // 细滚动条 + 滚动槽常驻固定：滚动条出现与否都
    // 不改变内容位置
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, scroll));
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget;
    Theme::setTransparentBackground(content);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 16, 0);
    contentLayout->setSpacing(0);
    scroll->setWidget(content);
    rootLayout->addWidget(scroll);

    // 类型按钮行。左留 kShadowMargin：与下方卡片本体（含阴影余量内缩）左对齐
    auto *typeRow = new QHBoxLayout;
    typeRow->setContentsMargins(kShadowMargin, 0, 0, 0);
    typeRow->setSpacing(10);
    const QStringList typeNames = {QStringLiteral("日报"), QStringLiteral("周报"), QStringLiteral("月报"),
                                   QStringLiteral("年报"), QStringLiteral("自定义")};
    for (int i = 0; i < 5; ++i) {
        // 悬停放大 1.05
        auto *button = new HoverScaleButton;
        button->setText(typeNames.at(i));
        button->setFixedSize(100, 40);
        button->setCheckable(true);
        connect(button, &QPushButton::clicked, this, [this, i]() {
            m_type = static_cast<Type>(i);
            updateTypeButtons();
            updateNavVisibility();
            loadReport();
        });
        typeRow->addWidget(button);
        m_typeButtons[i] = button;
    }
    typeRow->addStretch();
    contentLayout->addLayout(typeRow);
    contentLayout->addSpacing(24 - kShadowMargin); // + 卡片上缘余量 = 24px

    // 日期导航行：整组左对齐，组内紧排（间距 12）。左留 kShadowMargin 后
    // 「< 日期 >」的左缘与上方类型按钮、下方卡片本体（含阴影余量内缩）同一条竖线
    auto *navRow = new QHBoxLayout;
    navRow->setContentsMargins(kShadowMargin, 0, 0, 0);
    navRow->setSpacing(12);
    const auto makeNavButton = [this, &theme](const QString &text) {
        auto *button = new HoverScaleButton;
        button->setText(text);
        button->setFixedSize(50, 40);
        button->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: %1; color: %2; border: none; border-radius: 10px;"
            " font-size: 15px; }"
            "QPushButton:hover { background-color: %3; }")
                                  .arg(theme.hoverColor.name(), theme.textSecondary.name(),
                                       theme.secondaryBackground.name()));
        return button;
    };
    m_prevButton = makeNavButton(QStringLiteral("<"));
    m_nextButton = makeNavButton(QStringLiteral(">"));
    connect(m_prevButton, &QPushButton::clicked, this, [this]() {
        switch (m_type) {
        case Type::Daily: m_currentDate = m_currentDate.addDays(-1); break;
        case Type::Weekly: m_currentDate = m_currentDate.addDays(-7); break;
        case Type::Monthly: m_currentDate = m_currentDate.addMonths(-1); break;
        case Type::Yearly: m_currentDate = m_currentDate.addYears(-1); break;
        case Type::Custom: {
            const int span = int(m_currentDate.daysTo(m_currentEndDate)) + 1;
            m_currentDate = m_currentDate.addDays(-span);
            m_currentEndDate = m_currentEndDate.addDays(-span);
            m_customStartPicker->setSelectedDate(m_currentDate);
            m_customEndPicker->setSelectedDate(m_currentEndDate);
            break;
        }
        }
        if (m_type == Type::Daily) {
            m_dailyPicker->setSelectedDate(m_currentDate);
        }
        loadReport();
    });
    connect(m_nextButton, &QPushButton::clicked, this, [this]() {
        switch (m_type) {
        case Type::Daily: m_currentDate = m_currentDate.addDays(1); break;
        case Type::Weekly: m_currentDate = m_currentDate.addDays(7); break;
        case Type::Monthly: m_currentDate = m_currentDate.addMonths(1); break;
        case Type::Yearly: m_currentDate = m_currentDate.addYears(1); break;
        case Type::Custom: {
            const int span = int(m_currentDate.daysTo(m_currentEndDate)) + 1;
            m_currentDate = m_currentDate.addDays(span);
            m_currentEndDate = m_currentEndDate.addDays(span);
            m_customStartPicker->setSelectedDate(m_currentDate);
            m_customEndPicker->setSelectedDate(m_currentEndDate);
            break;
        }
        }
        if (m_type == Type::Daily) {
            m_dailyPicker->setSelectedDate(m_currentDate);
        }
        loadReport();
    });
    navRow->addWidget(m_prevButton);

    // 日期选择器（按钮样式 + 自绘月历弹窗）
    const auto makeDatePicker = [this]() {
        auto *picker = new CalendarDatePicker(this);
        connect(picker, &CalendarDatePicker::dateChanged, this, [this](const QDate &date) {
            // 换区间即换 query；渲染身份由 query/generation 比较，不必在这里手动失效。
            m_currentDate = date;
            loadReport();
        });
        return picker;
    };
    m_dailyPicker = makeDatePicker();
    m_dailyPicker->setSelectedDate(m_currentDate);
    m_dailyContainer = new QWidget;
    m_dailyContainer->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    {
        auto *layout = new QHBoxLayout(m_dailyContainer);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_dailyPicker);
    }
    navRow->addWidget(m_dailyContainer);

    m_customStartPicker = makeDatePicker();
    m_customEndPicker = makeDatePicker();
    m_customStartPicker->setSelectedDate(m_currentDate);
    m_customEndPicker->setSelectedDate(m_currentEndDate);
    connect(m_customStartPicker, &CalendarDatePicker::dateChanged, this, [this](const QDate &date) {
        m_currentDate = date;
        if (m_currentEndDate < m_currentDate) {
            m_currentEndDate = m_currentDate;
            m_customEndPicker->setSelectedDate(m_currentEndDate);
        }
        loadReport();
    });
    connect(m_customEndPicker, &CalendarDatePicker::dateChanged, this, [this](const QDate &date) {
        m_currentEndDate = date;
        if (m_currentEndDate < m_currentDate) {
            m_currentDate = m_currentEndDate;
            m_customStartPicker->setSelectedDate(m_currentDate);
        }
        loadReport();
    });
    m_customContainer = new QWidget;
    m_customContainer->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    {
        auto *layout = new QHBoxLayout(m_customContainer);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        layout->addWidget(m_customStartPicker);
        auto *to = new QLabel(QStringLiteral("  至  "));
        to->setStyleSheet(QStringLiteral("color: %1; font-size: 14px; background: transparent;")
                              .arg(theme.textTertiary.name()));
        layout->addWidget(to);
        layout->addWidget(m_customEndPicker);
    }
    navRow->addWidget(m_customContainer);

    m_rangeLabel = new QLabel;
    // Preferred 会吸走行内剩余空间把"下一个"推到最右（是顺序紧排））
    // 固定为文本宽度使整行左对齐
    m_rangeLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    m_rangeLabel->setStyleSheet(QStringLiteral(
        "color: %1; font-size: 16px; font-weight: bold; background: transparent;")
                                    .arg(theme.textPrimary.name()));
    navRow->addWidget(m_rangeLabel);
    navRow->addSpacing(12); // 下一个按钮外边距="12,0,0,0"
    navRow->addWidget(m_nextButton);
    contentLayout->addLayout(navRow);
    contentLayout->setAlignment(navRow, Qt::AlignLeft); // 整组靠左（组内 Fixed 紧排）
    contentLayout->addSpacing(20 - kShadowMargin); // + 卡片上缘余量 = 20px

    // 总览卡片：无描边，靠圆角阴影分层，悬停阴影加深 + 上浮
    auto *overviewCard = new HoverCardFrame;
    overviewCard->setShadowStyle(ThemeColor::CardBackground, 12, kShadowMargin);
    auto *overviewLayout = new QVBoxLayout(overviewCard);
    overviewLayout->setContentsMargins(kShadowMargin + kCardPadding, kShadowMargin + kCardPadding,
                                       kShadowMargin + kCardPadding, kShadowMargin + kCardPadding);
    overviewLayout->setSpacing(14);
    auto *overviewTitle = new QLabel(QStringLiteral("总览"));
    overviewTitle->setStyleSheet(QStringLiteral(
        "color: %1; background: transparent; border: none; font-size: 15px; font-weight: 600;")
                                     .arg(theme.textPrimary.name()));
    overviewLayout->addWidget(overviewTitle);
    auto *overviewGrid = new QGridLayout;
    overviewGrid->setHorizontalSpacing(12);
    overviewGrid->setVerticalSpacing(6);
    const QColor overviewColors[8] = {kOrange, kBlue, kGreen, kTeal, kPurple, kPink, kIndigo, kAmber};
    const QStringList overviewLabels = {QStringLiteral("番茄钟"), QStringLiteral("专注时长"),
                                        QStringLiteral("时间碎片"), QStringLiteral("碎片时长"),
                                        QStringLiteral("总时长"),   QStringLiteral("目标均时"),
                                        QStringLiteral("进行目标"), QStringLiteral("完成目标")};
    for (int i = 0; i < 8; ++i) {
        QWidget *item = statItem(overviewLabels.at(i), QStringLiteral("0"), overviewColors[i]);
        m_overviewValues[i] = statItemValue(item);
        overviewGrid->addWidget(item, i / 4, i % 4);
    }
    overviewLayout->addLayout(overviewGrid);
    contentLayout->addWidget(overviewCard);
    contentLayout->addSpacing(14 - 2 * kShadowMargin); // + 两卡片的余量 = 14px（余量 7 时为 0）

    // 目标统计卡片：同款阴影与悬停。
    // 在目标统计为空时整卡不创建，这里以可见性等效实现。
    auto *goalCard = new HoverCardFrame;
    goalCard->setShadowStyle(ThemeColor::CardBackground, 12, kShadowMargin);
    m_goalCard = goalCard;
    auto *goalLayout = new QVBoxLayout(goalCard);
    goalLayout->setContentsMargins(kShadowMargin + kCardPadding, kShadowMargin + kCardPadding,
                                   kShadowMargin + kCardPadding, kShadowMargin + kCardPadding);
    // 10 + 容器的 2px 顶部留白 = 按当前设计的 12px 间距
    goalLayout->setSpacing(10);

    auto *headerRow = new QHBoxLayout;
    auto *goalTitle = new QLabel(QStringLiteral("目标统计"));
    goalTitle->setStyleSheet(QStringLiteral(
        "color: %1; background: transparent; border: none; font-size: 15px; font-weight: 600;")
                                 .arg(theme.textPrimary.name()));
    headerRow->addWidget(goalTitle);
    headerRow->addStretch();

    m_searchEdit = new QLineEdit;
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索目标..."));
    m_searchEdit->setFixedSize(160, 32);
    // 悬停/聚焦时边框转为强调色（搜索框边框的进入/离开）
    // 这里**不要**写 color：QSS 一旦给了 color，Qt 会把占位文字按"该色 + 50% 透明度"
    // 绘制（实测 #111827@50%），比 TextTertiary #6B7280 淡约 20% 且改调色板无效。
    // 正文色由应用调色板的 QPalette::Text（= textPrimary）提供，与原来一致。
    m_searchEdit->setStyleSheet(QStringLiteral(
        "QLineEdit { background-color: %1; border: 1px solid %2; border-radius: 8px;"
        " font-size: 13px; padding: 0 10px; }"
        "QLineEdit:hover, QLineEdit:focus { border-color: %3; }")
                                    .arg(theme.cardBackground.name(), theme.borderColor.name(),
                                         theme.accentColor.name()));
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_searchText = text.trimmed();
        // 连打只重启这一只 200ms 单次表；trim 后与上次已应用词相同则连表都不挂。
        m_searchDebounce.setText(m_searchText);
    });
    headerRow->addWidget(m_searchEdit);

    auto *sortLabel = new QLabel(QStringLiteral("排序"));
    sortLabel->setStyleSheet(QStringLiteral(
        "color: %1; background: transparent; border: none; font-size: 12px; margin-right: 6px;")
                                 .arg(theme.textTertiary.name()));
    headerRow->addWidget(sortLabel);
    m_sortCombo = new SortComboBox;
    m_sortCombo->addItems({QStringLiteral("番茄钟"), QStringLiteral("专注时间"),
                           QStringLiteral("时间碎片"), QStringLiteral("碎片时长"),
                           QStringLiteral("总计时间"), QStringLiteral("番茄钟+碎片")});
    m_sortCombo->setCurrentIndex(5);
    m_sortCombo->setFixedSize(108, 28);
    m_sortCombo->setCursor(Qt::PointingHandCursor);
    // 弹出列表用 SortComboBox::showPopup 由 MenuPanel（与目标选择下拉同款）绘制，
    // 这里不再需要 QComboBox QAbstractItemView 的原生列表样式
    connect(m_sortCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_sortIndex = index;
        rebuildGoalList();
    });
    headerRow->addWidget(m_sortCombo);
    goalLayout->addLayout(headerRow);

    auto *goalsContainer = new QWidget;
    Theme::setTransparentBackground(goalsContainer);
    m_goalsLayout = new QVBoxLayout(goalsContainer);
    m_goalsLayout->setContentsMargins(0, 0, 0, 0);
    m_goalsLayout->setSpacing(4); // 条目自带 2px 上浮余量， +2+2 = 8px 视觉间距
    // 这里不能加 addStretch()：带弹性占位的容器在父布局眼中是"可伸长"的，
    // 于是页面多余的竖向空间会被卡片自己吃掉一截——目标只有一两条时，卡片
    // 下方就留下一大片空白（卡片高度是 Auto，永远贴合内容）。去掉弹性     // 占位后容器与卡片都严格取 sizeHint，多余空间全部落到页面末尾的 addStretch。
    goalLayout->addWidget(goalsContainer);

    m_emptyHint = new QLabel(QStringLiteral("没有匹配的目标"));
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setStyleSheet(QStringLiteral(
        "color: %1; background: transparent; border: none; font-size: 13px; padding: 12px 0;")
                                   .arg(theme.textTertiary.name()));
    m_emptyHint->hide();
    goalLayout->addWidget(m_emptyHint);

    contentLayout->addWidget(goalCard);
    contentLayout->addStretch();

    updateTypeButtons();
    updateNavVisibility();

    // 数据变更由读门面统一判定（goals.json / sessions.json 的变化，见 data/ReportReader.h）。
    // 窗口只认这一个信号：缓存归属、数据代推进与去抖都在 `StatsRepository` 里。
    connect(&m_reader, &ReportReader::changed, this, &ReportWindow::onDataChanged);
}

void ReportWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    Theme::registerThemeWindow(this);
    // 每次显示都刷一次（数据变了的话仓库会重取；同一份快照按键直接跳过重渲染）。
    loadReport();
}

ReportWindow::~ReportWindow() = default;

void ReportWindow::updateTypeButtons()
{
    for (int i = 0; i < 5; ++i) {
        const bool active = i == int(m_type);
        m_typeButtons[i]->setChecked(active);
        m_typeButtons[i]->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: %1; color: %2; border: none; border-radius: 10px;"
            " font-size: 15px; }")
                                            .arg(active ? Theme::current().accentColor.name()
                                                        : Theme::current().hoverColor.name(),
                                                 active ? QStringLiteral("white")
                                                        : Theme::current().textSecondary.name()));
    }
}

void ReportWindow::updateNavVisibility()
{
    m_dailyContainer->setVisible(m_type == Type::Daily);
    m_customContainer->setVisible(m_type == Type::Custom);
    m_rangeLabel->setVisible(m_type != Type::Daily && m_type != Type::Custom);
    if (m_type == Type::Daily) {
        m_dailyPicker->setSelectedDate(m_currentDate);
    } else if (m_type == Type::Custom) {
        m_customStartPicker->setSelectedDate(m_currentDate);
        m_customEndPicker->setSelectedDate(m_currentEndDate);
    }
}

QDate ReportWindow::rangeStart() const
{
    switch (m_type) {
    case Type::Weekly:
        return m_currentDate.addDays(-int(m_currentDate.dayOfWeek() % 7)); // 周日=0
    case Type::Monthly:
        return QDate(m_currentDate.year(), m_currentDate.month(), 1);
    case Type::Yearly:
        return QDate(m_currentDate.year(), 1, 1);
    default:
        return m_currentDate;
    }
}

QDate ReportWindow::rangeEnd() const
{
    switch (m_type) {
    case Type::Daily:
        return m_currentDate;
    case Type::Weekly:
        return rangeStart().addDays(6);
    case Type::Monthly:
        return QDate(m_currentDate.year(), m_currentDate.month(), 1).addMonths(1).addDays(-1);
    case Type::Yearly:
        return QDate(m_currentDate.year(), 12, 31);
    case Type::Custom:
        return m_currentEndDate;
    }
    return m_currentDate;
}

void ReportWindow::loadReport()
{
    const QDate start = rangeStart();
    const QDate end = rangeEnd();
    if (!start.isValid() || !end.isValid()) {
        return; // 导航越界（极端多次前后跳）时的兜底
    }

    switch (m_type) {
    case Type::Daily:
        m_rangeLabel->setText(QString());
        break;
    case Type::Weekly:
        m_rangeLabel->setText(QStringLiteral("%1 - %2")
                                  .arg(start.toString(QStringLiteral("yyyy年MM月dd日")),
                                       end.toString(QStringLiteral("yyyy年MM月dd日"))));
        break;
    case Type::Monthly:
        m_rangeLabel->setText(start.toString(QStringLiteral("yyyy年MM月")));
        break;
    case Type::Yearly:
        m_rangeLabel->setText(start.toString(QStringLiteral("yyyy年")));
        break;
    case Type::Custom:
        break;
    }

    // 一次取回整个区间的快照：区间缓存、句柄加载与归还都在读门面里（同 query 直接复用，
    // 不重新解析数据文件；数据变了由门面推进数据代）。
    //
    // `asOf` 由窗口注入"今天"：跨零点后同一区间也换了 query，必然重取一次。
    const ReportQuery query{start, end, QDate::currentDate()};
    const std::optional<ReportSnapshot> loaded = m_reader.load(query);
    // 渲染身份是纯判定（windows/ReportRender.h）：失败保留旧画面，同一 query +
    // generation 跳过重绘，任一变化才往下走。
    if (m_renderGate.observe(loaded) != ReportRenderGate::Decision::Render) {
        return;
    }
    const ReportSnapshot &snapshot = *loaded;

    // 总览（汇总）
    const ReportOverview &overview = snapshot.overview;
    m_overviewValues[0]->setText(QString::number(overview.pomodoroCount));
    m_overviewValues[1]->setText(formatHoursWithUnit(secondsToHours(overview.pomodoroSeconds)));
    m_overviewValues[2]->setText(QString::number(overview.fragmentCount));
    m_overviewValues[3]->setText(formatHoursWithUnit(secondsToHours(overview.fragmentSeconds)));
    m_overviewValues[4]->setText(formatHoursWithUnit(secondsToHours(overview.totalSeconds)));
    m_overviewValues[5]->setText(formatHoursWithUnit(overview.averageHoursPerGoal()));
    m_overviewValues[6]->setText(QString::number(overview.activeGoalCount));
    m_overviewValues[7]->setText(QString::number(overview.completedGoalCount));

    // 目标行：仓库已把借用指针转成值（本窗口不再碰 char*）
    m_goalRows.clear();
    m_goalRows.reserve(snapshot.goalRows.size());
    for (const ReportGoalRow &source : snapshot.goalRows) {
        GoalRow row;
        row.title = source.title;
        row.focusSessions = source.focusSessions;
        row.totalSeconds = source.totalSeconds;
        row.pomodoroFocusSeconds = source.pomodoroFocusSeconds;
        row.pomodoroCount = source.pomodoroCount;
        row.stopwatchSeconds = source.stopwatchSeconds;
        row.countdownSeconds = source.countdownSeconds;
        row.fragmentCount = source.fragmentCount;
        row.isCompleted = source.isCompleted;
        row.isFailed = source.isFailed;
        row.isPending = source.isPending;
        row.isRecurring = source.isRecurring;
        row.recurringCompletions = source.recurringCompletions;
        row.prepare(); // 小写标题 + 五格文案：搜索/排序不再重算
        m_goalRows.append(row);
    }

    // 空状态（目标统计为空时整张目标统计卡片不创建）
    m_goalCard->setVisible(!m_goalRows.isEmpty());

    rebuildGoalList();
}

void ReportWindow::onDataChanged()
{
    // 数据变了：仓库已推进数据代，下一次 report() 会拿到新的 generation，于是必然重绘。
    //
    // 重取要**立刻**做（而不是等下次显示），因为用户看到的窗口就开着；不立刻做的话
    // 数字会停在变化前，直到他自己操作一次。真正的解析发生在 report() 里。
    if (isVisible()) {
        loadReport();
    }
}

GoalItemCard *ReportWindow::createGoalItem()
{
    auto *item = new GoalItemCard;
    item->setBorderStyle(ThemeColor::CardBackground, ThemeColor::BorderColor, 1.0, 10);
    item->hide();
    return item;
}

void ReportWindow::rebuildGoalList()
{
    // 任何一次重建都先消费当前搜索词、停掉挂起的表（与 GoalsPage::refresh 同一条，ADR-0066）：
    // 连续击键只在停手后筛一次；切排序/切类型/数据变化则会立刻用最新词筛一次并取消补跑。
    m_searchDebounce.cancelPending(m_searchText);

    // 搜索 + 排序：只产出「可见下标」，不再逐键复制整行、逐行 toLower、逐行重算文案。
    // `m_goalRows` 在 `loadReport()` 取数那一次已经 `prepare()` 过；这里只读缓存。
    const QVector<int> visible =
        report_rows::visibleOrder(m_goalRows, m_searchText.toLower(), m_sortIndex);

    // 目标统计本身为空时整卡隐藏（见 loadReport），
    // "没有匹配的目标"只在有目标但搜索过滤后为空时出现
    m_emptyHint->setVisible(!m_goalRows.isEmpty() && visible.isEmpty());

    // 重建期间整体停绘，避免"旧条目先消失再出现"的闪烁（对应 Q：年报切换闪一下）
    QWidget *goalsParent = m_goalsLayout->parentWidget();
    if (goalsParent != nullptr) {
        goalsParent->setUpdatesEnabled(false);
    }

    // 控件池按需扩容：条目数少于历史峰值时复用已有卡片，仅隐藏多余条目。
    // 池内卡片按加入顺序留在布局里（隐藏的控件不参与布局计算），日常切换既没有
    // 控件创建/销毁，也没有逐条目的 setText 与几何失效。
    // 注意：只能用 addWidget 追加——容器里没有末尾 stretch 了，插到 count()-1 之
    // 把新卡片插到旧卡片之前，布局顺序与排序结果不一致（首行会被挤到最后）。
    //
    // **这里刻意不走 `controls/RowHost`**：本列表是**按序号**复用的，而序号与"这一行的
    // 身份"无关（换个排序就换序号、换个区间就换数据），键控复用在这里用不上——那会退化成
    // "每轮全部退役 + 重建"。现状已经是这个列表的最小工作量。
    // 代价说清楚：排序/搜索会重新排布，**滚动位置不保留**（时间线那边由 RowHost 负责）。
    while (m_itemPool.size() < visible.size()) {
        GoalItemCard *item = createGoalItem();
        m_goalsLayout->addWidget(item);
        m_itemPool.append(item);
    }

    for (int i = 0; i < m_itemPool.size(); ++i) {
        GoalItemCard *item = m_itemPool.at(i);
        if (i >= visible.size()) {
            item->hide();
            continue;
        }
        const ReportRow &row = m_goalRows.at(visible.at(i));
        const bool isRecurringCompletion = row.isRecurring && row.recurringCompletions > 0;
        const bool hasBorder = row.isCompleted || row.isFailed || row.isPending || isRecurringCompletion;
        const QColor borderColor = (row.isCompleted || isRecurringCompletion)
                                       ? kGreen
                                       : (row.isFailed ? kRed : kAmber);
        item->setRowData(row.title, hasBorder, borderColor, isRecurringCompletion,
                         row.recurringCompletions, row.isCompleted, row.isFailed, row.isPending,
                         row.values);
        item->show();
    }

    if (goalsParent != nullptr) {
        goalsParent->setUpdatesEnabled(true);
    }
}

} // namespace jiwei
