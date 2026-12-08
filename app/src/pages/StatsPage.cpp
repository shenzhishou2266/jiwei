#include "StatsPage.h"

#include "controls/HoverEffects.h"
#include "controls/ScrollSurface.h"
#include "controls/VectorIcon.h"
#include "core/Guard.h"
#include "data/StatsDelta.h"
#include "durationtext.h"
#include "theme/Theme.h"
#include "windows/ReportWindow.h"
#include <QEasingCurve>
#include <QElapsedTimer>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRect>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QVariantAnimation>

namespace jiwei
{
namespace
{
// 统计页配色统一取自主题角色（色值集中在 Theme::applySemanticColors 定义，
// 页面内不再写死色值）：改色只改主题那一处，自绘与样式表都跟着走。
QColor kOrange() { return Theme::color(ThemeColor::Orange); } // 番茄
QColor kTeal() { return Theme::color(ThemeColor::Teal); }        // 碎片
QColor kBlue() { return Theme::color(ThemeColor::StatusBlue); }
QColor kPurple() { return Theme::color(ThemeColor::Violet); }
QColor kGreen() { return Theme::color(ThemeColor::StatusGreen); }
QColor kPink() { return Theme::color(ThemeColor::Pink); }
QColor kIndigo() { return Theme::color(ThemeColor::Indigo); }
QColor kLabelGray() { return Theme::color(ThemeColor::Gray500); }
QColor kChangePositive() { return Theme::color(ThemeColor::ChangePositive); }
QColor kEmptyCell() { return Theme::color(ThemeColor::HeatmapCell); } // 无活动底色（明暗反转）

/// 星期日…星期六（热力图与周柱图共用一份；paintEvent 里不再每帧拼 7 个 QString）。
const QStringList &weekdayNames()
{
    static const QStringList names = {QStringLiteral("日"), QStringLiteral("一"),
                                      QStringLiteral("二"), QStringLiteral("三"),
                                      QStringLiteral("四"), QStringLiteral("五"),
                                      QStringLiteral("六")};
    return names;
}

constexpr int kCols = 12;                    // 热力图 12 周
constexpr int kRows = 7;                     // 日..六
constexpr int kCell = 36;                    // 格距（含 2px 边距）
constexpr int kLabelW = 60;                  // 星期标签列宽
constexpr int kMonthH = 28;                  // 月份标签行高
constexpr int kCellPad = 2;                  // 单元格与格距的内缩
// 悬停放大 1.2 后单元格会外溢约 3.2px（日历格的缩放变换）。
// 四周留出余量，避免首末行列的放大格被控件矩形裁掉。
constexpr int kHoverMargin = 4;
// 日历格样式：悬停放大到 1.2，动作时长 0.15s。
constexpr qreal kCellHoverScale = 1.2;
constexpr int kCellScaleDurationMs = 150;

// 混合番茄钟(橙)与碎片(青绿)颜色：360 分钟满强度，sqrt 缓动（对应 BlendActivityColor）。
// 两套主题表达强度的手法不同（见下），但活动色本身都由这里算出。
QColor blendActivityColor(int pomodoroMinutes, int fragmentMinutes)
{
    const double p = qMin(1.0, pomodoroMinutes / 360.0);
    const double f = qMin(1.0, fragmentMinutes / 360.0);
    const double total = p + f;
    if (total <= 0) {
        return kEmptyCell();
    }
    const double pRatio = p / (p + f);
    const double fRatio = f / (p + f);
    const double tR = kOrange().red() * pRatio + kTeal().red() * fRatio;
    const double tG = kOrange().green() * pRatio + kTeal().green() * fRatio;
    const double tB = kOrange().blue() * pRatio + kTeal().blue() * fRatio;
    const double eased = qMin(1.0, total);
    const double k = std::sqrt(eased);
    const QColor cell = kEmptyCell();
    if (!Theme::isDark()) {
        // 亮色主题的格子是深色（与暗色主题反相）：从深色格子往活动色连续插值必然经过
        // 褐色/墨绿这类泥点，强度也读不出来。所以活动格不拿格子底色打底，直接给
        // "粉彩 → 原色"的梯度：低强度是浅粉彩、高强度是饱和原色，在深格阵里像发光点。
        const double t = 0.5 + 0.5 * k;
        return QColor(int(255 + (tR - 255) * t), int(255 + (tG - 255) * t),
                      int(255 + (tB - 255) * t));
    }
    // 暗色主题：浅色格子往活动色混，强度越高越上色（原观感，保持不变）
    return QColor(int(cell.red() + (tR - cell.red()) * k),
                  int(cell.green() + (tG - cell.green()) * k),
                  int(cell.blue() + (tB - cell.blue()) * k));
}

// 小时文案：0 显示 "0"，否则保留一位小数。
// 实现搬去 `durationtext.h`（此前与 ReportWindow 逐字重复两份），这里只保留调用。

// 文本标签：px 字号与逻辑像素一一对应。
//
// 字号/字重走控件字体而不是样式表：loadData() 每次刷新都会用 setStyleSheet("color: …")
// **整体替换**这些标签的样式表（"比昨天多 N 个"等副标题会换色），写在 QSS 里的
// font-size/font-weight 会被一并丢掉——副标题会从 11px 跳回默认字号，版式跟着变。
QFont labelFont(const QFont &base, int px, bool bold)
{
    QFont font = base;
    font.setPixelSize(px);
    font.setBold(bold);
    return font;
}

QLabel *textLabel(const QString &text, int px, const QColor &color, bool bold = false)
{
    auto *label = new QLabel(text);
    label->setFont(labelFont(label->font(), px, bold));
    label->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;")
                             .arg(color.name()));
    return label;
}

// 固定色文本（统计页写死的标签灰/语义色，不随主题变化 → 换主题时不重染）
QLabel *fixedTextLabel(const QString &text, int px, const QColor &color, bool bold = false)
{
    QLabel *label = textLabel(text, px, color, bold);
    Theme::markFixedColors(label);
    return label;
}

// 把「与昨天相比」的结果落到副标题标签上（文案 + 字色）。
//
// 放在页面里而不是 data/StatsDelta 里：那个模块是纯口径（可单测、不碰控件），
// 而"把结果写进 QLabel"是视图的事——留在那边会把 Theme.cpp 拖成测试的链接依赖。
//
// 只 setStyleSheet 颜色：整体替换样式表会把 QSS 里的 font-size/font-weight 一并丢掉，
// 所以字号/字重必须是设在控件 QFont 上的（见 textLabel / labelFont）。
void applyDelta(QLabel *label, const StatsDelta &delta)
{
    if (label == nullptr) {
        return;
    }
    if (label->text() != delta.text) {
        label->setText(delta.text);
    }
    // 每次 loadData 都会调到这里；多数刷新颜色没变（只是数字变了），不必重解析样式表。
    const QString style = QStringLiteral("color: %1;").arg(Theme::color(delta.role).name());
    if (label->styleSheet() != style) {
        label->setStyleSheet(style);
    }
}

// 统计卡片内的一组 值+单位。
QHBoxLayout *valueRow(QLabel **valueSlot, const QColor &color, const QString &unit, int px)
{
    auto *value = new QLabel(QStringLiteral("0"));
    value->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;"
                                        " font-size: %2px; font-weight: bold;")
                             .arg(color.name())
                             .arg(px));
    // 值色与单位灰都是统计页写死的固定色，不随主题变化
    Theme::markFixedColors(value);
    *valueSlot = value;
    auto *row = new QHBoxLayout;
    row->setSpacing(3);
    row->addWidget(value);
    auto *unitLabel = textLabel(unit, 13, kLabelGray());
    unitLabel->setStyleSheet(
        QStringLiteral("color: %1; background: transparent; border: none;"
                       " font-size: 13px; padding-bottom: 5px;")
            .arg(kLabelGray().name()));
    Theme::markFixedColors(unitLabel);
    row->addWidget(unitLabel, 0, Qt::AlignBottom);
    row->addStretch();
    return row;
}

// 卡片：标题 + 内容。
// 无描边，靠圆角阴影分层，悬停时阴影加深 + 上浮。
// 阴影需要在卡片四周留绘制余量，余量同时决定卡片间的视觉间距（相邻卡片各让出一份，
// 网格间距置 0 → 视觉间距 = 2*kShadowMargin = 12px；实测统计页为 12.5px）。
constexpr int kShadowMargin = 6;
constexpr int kCardPadding = 14; // 卡片本体到内容的留白（内边距=14）

HoverCardFrame *statCard()
{
    auto *card = new HoverCardFrame;
    card->setShadowStyle(ThemeColor::CardBackground, 12, kShadowMargin);
    return card;
}

// 报表图标：统计页报表按钮的路径数据（24x24 视图框）。
constexpr const char *kReportIcon =
    "M19,3H5C3.89,3 3,3.89 3,5V19C3,20.1 3.89,21 5,21H19C20.1,21 21,20.1 21,19V5"
    "C21,3.89 20.1,3 19,3M19,19H5V5H19V19M17,12H7V10H17V12M14,16H7V14H14V16M14,8H7V6H14V8Z";
} // namespace

// ---- HeatmapWidget ----

HeatmapWidget::HeatmapWidget(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    // 宽度左侧留给星期标签列，右侧留一列同样宽的空白：控件在卡片里是居中的，
    // 只有左右对称时"格子阵"才会正中对齐（否则标签占位把格子整体推到偏右）。
    setFixedSize(2 * kLabelW + kCols * kCell + 2 * kHoverMargin, kMonthH + kRows * kCell + 2 * kHoverMargin);
    m_tooltip = new HoverTooltip(this);
}

void HeatmapWidget::setCells(const QVector<Cell> &cells)
{
    m_cells = cells;
    ++m_cellsRevision; // 同一 index 的文案可能变了；下一拍不要再用同格早退
    update();
}

QSize HeatmapWidget::sizeHint() const
{
    return QSize(2 * kLabelW + kCols * kCell + 2 * kHoverMargin, kMonthH + kRows * kCell + 2 * kHoverMargin);
}

QRectF HeatmapWidget::cellRect(int col, int row) const
{
    return QRectF(kHoverMargin + kLabelW + col * kCell + kCellPad,
                  kHoverMargin + kMonthH + row * kCell + kCellPad, kCell - 2 * kCellPad,
                  kCell - 2 * kCellPad);
}

QPoint HeatmapWidget::cellCenter(int index) const
{
    if (index < 0 || index >= m_cells.size()) {
        return QPoint();
    }
    return cellRect(index / kRows, index % kRows).center().toPoint();
}

int HeatmapWidget::cellIndexAt(const QPointF &pos) const
{
    const int col = int((pos.x() - kHoverMargin - kLabelW) / kCell);
    const int row = int((pos.y() - kHoverMargin - kMonthH) / kCell);
    const int index = col * kRows + row;
    if (col < 0 || col >= kCols || row < 0 || row >= kRows || index >= m_cells.size()) {
        return -1;
    }
    return index;
}

void HeatmapWidget::setHoveredIndex(int index)
{
    if (index == m_hoveredIndex) {
        return;
    }
    if (m_hoveredIndex >= 0) {
        animateCell(m_hoveredIndex, 1.0);
    }
    m_hoveredIndex = index;
    if (index >= 0) {
        animateCell(index, kCellHoverScale);
    }
}

void HeatmapWidget::animateCell(int index, qreal target)
{
    // 同一格子的动画互斥：快速划过时旧动画先停掉，避免两个动画同时写同一格的缩放值
    if (QVariantAnimation *existing = m_cellAnimations.take(index)) {
        existing->stop();
        existing->deleteLater();
    }
    auto *animation = new QVariantAnimation(this);
    m_cellAnimations.insert(index, animation);
    animation->setDuration(kCellScaleDurationMs);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->setStartValue(m_cellScales.value(index, 1.0));
    animation->setEndValue(target);
    connect(animation, &QVariantAnimation::valueChanged, this,
            [this, index](const QVariant &value) {
                m_cellScales.insert(index, value.toReal());
                update();
            });
    connect(animation, &QVariantAnimation::finished, this, [this, index, animation, target]() {
        // 该格可能已被更新的一次动画接管，只有自己仍是当前动画时才清理表项
        if (m_cellAnimations.value(index) == animation) {
            m_cellAnimations.remove(index);
        }
        if (qFuzzyCompare(target, 1.0) && qFuzzyCompare(m_cellScales.value(index, 1.0), 1.0)) {
            m_cellScales.remove(index);
        }
    });
    animation->start();
}

void HeatmapWidget::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QColor weekdayColor = Theme::color(ThemeColor::HeatmapLabel);
    const QColor monthColor = Theme::color(ThemeColor::HeatmapLabel);
    const int originX = kHoverMargin;
    const int originY = kHoverMargin;

    // 星期标签（右对齐，外边距 0,0,12,0）
    QFont font = painter.font();
    font.setPointSize(12);
    painter.setFont(font);
    for (int row = 0; row < kRows; ++row) {
        painter.setPen(weekdayColor);
        painter.drawText(QRect(originX, originY + kMonthH + row * kCell, kLabelW - 12, kCell),
                         Qt::AlignRight | Qt::AlignVCenter, weekdayNames().at(row));
    }

    // 月份标签：取前三个"该周包含 1 号"的列（对应 UpdateMonthLabels）
    int monthColumns[3] = {-1, -1, -1};
    int monthNumbers[3] = {0, 0, 0};
    int found = 0;
    for (int col = 0; col < kCols && found < 3; ++col) {
        for (int row = 0; row < kRows; ++row) {
            const int index = col * kRows + row;
            if (index >= m_cells.size()) {
                break;
            }
            if (m_cells.at(index).date.day() == 1) {
                monthColumns[found] = col;
                monthNumbers[found] = m_cells.at(index).date.month();
                ++found;
                break;
            }
        }
    }
    painter.setPen(monthColor);
    for (int i = 0; i < 3; ++i) {
        if (monthColumns[i] >= 0) {
            painter.drawText(QRect(originX + kLabelW + monthColumns[i] * kCell, originY, kCell, kMonthH),
                             Qt::AlignCenter, QString::number(monthNumbers[i]));
        }
    }

    // 单元格：悬停格最后绘制（放大后盖在相邻格之上，后置元素优先）
    const QDate today = QDate::currentDate();
    const auto drawCell = [&](int col, int row, int index) {
        const Cell &cell = m_cells.at(index);
        QRectF rect = cellRect(col, row);
        const qreal scale = m_cellScales.value(index, 1.0);
        if (!qFuzzyCompare(scale, 1.0)) {
            rect = QRectF(rect.center().x() - rect.width() * scale / 2,
                          rect.center().y() - rect.height() * scale / 2, rect.width() * scale,
                          rect.height() * scale);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(blendActivityColor(cell.focusSeconds / 60, cell.fragmentSeconds / 60));
        painter.drawRoundedRect(rect, 4, 4);
        if (cell.date == today) {
            painter.setPen(QPen(kOrange(), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(rect.adjusted(1, 1, -1, -1), 4, 4);
        }
    };
    for (int col = 0; col < kCols; ++col) {
        for (int row = 0; row < kRows; ++row) {
            const int index = col * kRows + row;
            if (index >= m_cells.size() || index == m_hoveredIndex) {
                continue;
            }
            drawCell(col, row, index);
        }
    }
    if (m_hoveredIndex >= 0 && m_hoveredIndex < m_cells.size()) {
        drawCell(m_hoveredIndex / kRows, m_hoveredIndex % kRows, m_hoveredIndex);
    }
}

void HeatmapWidget::mouseMoveEvent(QMouseEvent *event)
{
    const int index = cellIndexAt(event->position());
    if (index == m_hoveredIndex && m_cellsRevision == m_tooltipRevision) {
        // 同一格内移动是纯死工作：setHoveredIndex 同格早退，updateTarget 同文本早退。
        // 文案（日期 + 最多三段统计）只在真的跨格、或格子数据换了一代时构建。
        QWidget::mouseMoveEvent(event);
        return;
    }
    setHoveredIndex(index);

    QString text;
    if (index >= 0) {
        ++m_tooltipTextBuilds;
        const Cell &cell = m_cells.at(index);
        text = cell.date.toString(QStringLiteral("yyyy-MM-dd"));
        if (cell.focusSessions > 0) {
            text += QStringLiteral("\n番茄钟: %1 个 (%2分钟)")
                        .arg(cell.focusSessions)
                        .arg(cell.focusSeconds / 60);
        }
        if (cell.fragmentSessions > 0) {
            text += QStringLiteral("\n时间碎片: %1 个 (%2分钟)")
                        .arg(cell.fragmentSessions)
                        .arg(cell.fragmentSeconds / 60);
        }
        if (cell.completedGoals > 0) {
            text += QStringLiteral("\n完成目标: %1 个").arg(cell.completedGoals);
        }
    }
    m_tooltipRevision = m_cellsRevision;
    m_tooltip->updateTarget(index, text, event->globalPosition().toPoint());
    QWidget::mouseMoveEvent(event);
}

void HeatmapWidget::leaveEvent(QEvent *event)
{
    setHoveredIndex(-1);
    m_tooltip->updateTarget(-1, QString(), QPoint());
    QWidget::leaveEvent(event);
}

// ---- WeeklyBarsWidget ----

namespace
{
constexpr int kBarAreaH = 80;   // 柱区高
constexpr int kLabelRowH = 28;  // 星期标签行高
constexpr int kBarColW = 68;    // 列宽
constexpr int kBarW = 52;       // 柱宽
} // namespace

WeeklyBarsWidget::WeeklyBarsWidget(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setFixedSize(7 * kBarColW, kBarAreaH + kLabelRowH);
    m_tooltip = new HoverTooltip(this);
}

void WeeklyBarsWidget::setBars(const QVector<DayBar> &bars)
{
    m_bars = bars;
    ++m_barsRevision; // 同柱内文案依赖柱值：换了一代就让下一拍重拼
    update();
}

QSize WeeklyBarsWidget::sizeHint() const
{
    return QSize(7 * kBarColW, kBarAreaH + kLabelRowH);
}

// 柱高换算与 paintEvent 同源（高度计算）。
int WeeklyBarsWidget::barTop(int index) const
{
    int maxTotalSeconds = 0;
    for (const DayBar &bar : m_bars) {
        maxTotalSeconds = qMax(maxTotalSeconds, bar.pomSeconds + bar.fragmentSeconds);
    }
    if (maxTotalSeconds == 0) {
        maxTotalSeconds = 3600;
    }
    const DayBar &bar = m_bars.at(index);
    const int total = bar.pomSeconds + bar.fragmentSeconds;
    if (total <= 0) {
        return -1;
    }
    const int barHeight = qMax(8, int(65 * (double(total) / maxTotalSeconds)));
    return kBarAreaH - barHeight;
}

QPoint WeeklyBarsWidget::barCenter(int index) const
{
    if (index < 0 || index >= m_bars.size()) {
        return QPoint();
    }
    const int x = index * kBarColW + kBarColW / 2;
    const int top = barTop(index);
    return QPoint(x, top < 0 ? kBarAreaH - 4 : (top + kBarAreaH) / 2);
}

// 命中测试：只认柱身矩形，柱外空白不弹提示（提示挂在两段边框上）。
int WeeklyBarsWidget::barIndexAt(const QPointF &pos) const
{
    const int index = int(pos.x() / kBarColW);
    if (index < 0 || index >= 7 || index >= m_bars.size()) {
        return -1;
    }
    const int x = index * kBarColW + (kBarColW - kBarW) / 2;
    const int top = barTop(index);
    if (top < 0 || pos.y() < top || pos.y() > kBarAreaH || pos.x() < x || pos.x() > x + kBarW) {
        return -1;
    }
    return index;
}

void WeeklyBarsWidget::setHoveredIndex(int index)
{
    if (index == m_hoveredIndex) {
        return;
    }
    m_hoveredIndex = index;
    update();
}

void WeeklyBarsWidget::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    int maxTotalSeconds = 0;
    for (const DayBar &bar : std::as_const(m_bars)) {
        maxTotalSeconds = qMax(maxTotalSeconds, bar.pomSeconds + bar.fragmentSeconds);
    }
    if (maxTotalSeconds == 0) {
        maxTotalSeconds = 3600;
    }

    const QStringList &dayNames = weekdayNames();
    const QColor labelColor(0x9C, 0xA3, 0xAF);

    for (int i = 0; i < 7 && i < m_bars.size(); ++i) {
        const DayBar &bar = m_bars.at(i);
        const int total = bar.pomSeconds + bar.fragmentSeconds;
        const double ratio = double(total) / maxTotalSeconds;
        const int barHeight = total > 0 ? qMax(8, int(65 * ratio)) : 0;
        const int pomHeight = total > 0 ? qMax(0, int(barHeight * double(bar.pomSeconds) / total)) : 0;
        const int fragHeight = barHeight - pomHeight;

        const int x = i * kBarColW + (kBarColW - kBarW) / 2;
        // 整柱圆角路径内分段填充：外角圆滑（圆角组合）
        if (barHeight > 0) {
            QPainterPath path;
            path.addRoundedRect(QRectF(x, kBarAreaH - barHeight, kBarW, barHeight), 4, 4);
            painter.setPen(Qt::NoPen);
            painter.setClipPath(path);
            painter.setBrush(kTeal());
            painter.drawRect(QRectF(x, kBarAreaH - barHeight, kBarW, fragHeight));
            painter.setBrush(kOrange());
            painter.drawRect(QRectF(x, kBarAreaH - pomHeight, kBarW, pomHeight));
            painter.setClipping(false);
        }

        painter.setPen(labelColor);
        painter.drawText(QRect(i * kBarColW, kBarAreaH, kBarColW, kLabelRowH), Qt::AlignCenter,
                         dayNames.at(i));
    }
}

void WeeklyBarsWidget::mouseMoveEvent(QMouseEvent *event)
{
    const int index = barIndexAt(event->position());
    if (index == m_hoveredIndex && m_barsRevision == m_tooltipRevision) {
        // 与热力图同一条：同一根柱内移动不重建提示，也不碰 tooltip。
        QWidget::mouseMoveEvent(event);
        return;
    }
    setHoveredIndex(index);

    QString text;
    if (index >= 0) {
        ++m_tooltipTextBuilds;
        const DayBar &bar = m_bars.at(index);
        const QStringList &dayNames = weekdayNames();
        const int total = bar.pomSeconds + bar.fragmentSeconds;
        text = QStringLiteral("%1: 番茄钟 %2分钟, 碎片 %3分钟, 合计 %4分钟")
                   .arg(dayNames.at(index))
                   .arg(bar.pomSeconds / 60)
                   .arg(bar.fragmentSeconds / 60)
                   .arg(total / 60);
    }
    m_tooltipRevision = m_barsRevision;
    m_tooltip->updateTarget(index, text, event->globalPosition().toPoint());
    QWidget::mouseMoveEvent(event);
}

void WeeklyBarsWidget::leaveEvent(QEvent *event)
{
    setHoveredIndex(-1);
    m_tooltip->updateTarget(-1, QString(), QPoint());
    QWidget::leaveEvent(event);
}

// ---- StatsPage ----

StatsPage::StatsPage(const AppContext &context, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
{
    buildUi();
    // 数据变了只做"要不要刷"的判断：可见立即重算；不可见只记脏，等 showEvent 补一次。
    // 统计页在主窗启动时就创建、但通常不可见；此前无条件接 `loadData()`，后台每秒的
    // 会话写入都会让隐藏页把 sessions/goals 重新解析一遍（ADR-0065）。
    // 接**仓库的** `changed()` 而不是监视器的 `dataChanged()`：页面不必知道缓存什么时候失效。
    connect(m_context.stats, &StatsRepository::changed, this, &StatsPage::onDataChanged);
    // 构造时不预载：首次显示由 showEvent 走同一条刷新路径（闸门初始就是脏的），
    // 避免"启动时隐藏页先算一遍、首次打开再算一遍"。
}

void StatsPage::buildUi()
{
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(20, 0, 20, 0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    // 细滚动条（细滚动条；QScrollArea 自带的系统滚动条在 Windows 11
    // 上是带箭头的宽条，与观感差距明显）+ 滚动槽常驻固定：滚动条出现与否
    // 都不改变内容位置
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, scroll));
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_content = new ScrollSurface;
    auto *layout = new QVBoxLayout(m_content);
    // 设计：外层网格外边距=20、标题外边距 0,20,0,4 → 内容顶部 40、底部 20
    layout->setContentsMargins(0, 20 + 20, 8, 20);
    layout->setSpacing(0);
    layout->setAlignment(Qt::AlignHCenter);
    auto *column = new QWidget;
    // 640 + 两侧阴影余量：卡片本体宽度仍是 640（对应布局最大宽=640）
    column->setMaximumWidth(640 + 2 * kShadowMargin);
    Theme::setTransparentBackground(column);
    auto *col = new QVBoxLayout(column);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    layout->addWidget(column);
    scroll->setWidget(m_content);
    rootLayout->addWidget(scroll);

    // 标题（26px）
    auto *title = textLabel(QStringLiteral("积土成山，风雨兴焉"), 26, Theme::current().textPrimary, true);
    title->setAlignment(Qt::AlignCenter);
    col->addWidget(title);
    col->addSpacing(4);
    auto *subtitle = textLabel(QStringLiteral("你的每一份努力，都会被记录"), 13, Theme::current().textTertiary);
    subtitle->setAlignment(Qt::AlignCenter);
    col->addWidget(subtitle);
    col->addSpacing(24);

    // 日期胶囊 + 报表按钮
    auto *dateRow = new QHBoxLayout;
    dateRow->setAlignment(Qt::AlignCenter);
    auto *datePill = new QFrame;
    datePill->setStyleSheet(QStringLiteral(
        "background-color: %1; border-radius: 10px;")
                                .arg(Theme::current().cardBackground.name()));
    auto *pillLayout = new QHBoxLayout(datePill);
    pillLayout->setContentsMargins(14, 8, 14, 8);
    m_dateLabel = textLabel(QString(), 15, Theme::current().textPrimary);
    pillLayout->addWidget(m_dateLabel);
    dateRow->addWidget(datePill);

    // 报表按钮：为 36x36 圆角方块 + 单色路径图标（悬停放大 1.05）。
    // 此前用 📋 emoji，字体渲染出的彩色图标与单色图标不一致。
    auto *reportButton = new HoverScaleButton;
    reportButton->setFixedSize(36, 36);
    reportButton->setIconSize(QSize(24, 24));
    setThemedIcon(reportButton, QString::fromUtf8(kReportIcon), ThemeColor::TextPrimary, 24);
    reportButton->setToolTip(QStringLiteral("报表"));
    reportButton->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; border: none; border-radius: 8px; }"
        "QPushButton:hover { background-color: %2; }")
                                    .arg(Theme::current().hoverColor.name(),
                                         Theme::current().secondaryBackground.name()));
    connect(reportButton, &QPushButton::clicked, this, [this]() {
        auto *window = new ReportWindow(*m_context.reportReader);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->show();
        window->raise();
    });
    dateRow->addSpacing(12);
    dateRow->addWidget(reportButton);
    col->addLayout(dateRow);
    col->addSpacing(14); // 14 + 卡片阴影余量 6 = 与原 20px 间距一致

    // 六张今日卡片（2 列 × 3 行）
    auto *cardsGrid = new QGridLayout;
    // 卡片自带 kShadowMargin 的阴影绘制余量：间距置 0，视觉间距 = 2*kShadowMargin = 12px（实测 12.5px）
    cardsGrid->setHorizontalSpacing(0);
    cardsGrid->setVerticalSpacing(0);
    const auto makeCard = [this, cardsGrid](int row, int colIndex, const QString &title, const QColor &color,
                                            const QString &unit, QLabel **valueSlot, QLabel **subSlot) {
        auto *card = statCard();
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding);
        cardLayout->setSpacing(6);
        cardLayout->addWidget(fixedTextLabel(title, 12, kLabelGray()));
        QLabel *value = nullptr;
        cardLayout->addLayout(valueRow(&value, color, unit, 28));
        *valueSlot = value;
        auto *sub = fixedTextLabel(QStringLiteral("暂无数据"), 11, kChangePositive());
        // 对象名：便于探针按名字读这四个「与昨天相比」副标题（核对差值的升/降/持平分支）。
        // 对象名沿用成员名，探针那边一一对应。
        sub->setObjectName(subSlot == &m_todayPomodorosChange     ? QStringLiteral("todayPomodorosChange")
                           : subSlot == &m_todayHoursChange       ? QStringLiteral("todayHoursChange")
                           : subSlot == &m_todayFragmentsChange   ? QStringLiteral("todayFragmentsChange")
                           : subSlot == &m_todayFragmentHoursChange
                               ? QStringLiteral("todayFragmentHoursChange")
                                                                  : QStringLiteral("cardSub"));
        *subSlot = sub;
        cardLayout->addWidget(sub);
        cardsGrid->addWidget(card, row, colIndex);
    };
    {
        QLabel *unused = nullptr;
        makeCard(0, 0, QStringLiteral("今日番茄"), kOrange(), QStringLiteral("个"), &m_todayPomodoros,
                 &m_todayPomodorosChange);
        makeCard(0, 1, QStringLiteral("专注时长"), kBlue(), QStringLiteral("小时"), &m_todayHours,
                 &m_todayHoursChange);
        makeCard(1, 0, QStringLiteral("今日碎片"), kGreen(), QStringLiteral("个"), &m_todayFragments,
                 &m_todayFragmentsChange);
        makeCard(1, 1, QStringLiteral("碎片时长"), kPurple(), QStringLiteral("小时"), &m_todayFragmentHours,
                 &m_todayFragmentHoursChange);
        makeCard(2, 0, QStringLiteral("连续打卡"), kPink(), QStringLiteral("天"), &m_streakDays, &unused);
        unused->setText(QStringLiteral("开始你的专注之旅"));
        unused->setStyleSheet(
            QStringLiteral("color: %1; background: transparent; border: none; font-size: 11px;")
                .arg(kLabelGray().name()));
        makeCard(2, 1, QStringLiteral("进行目标"), kIndigo(), QStringLiteral("个"), &m_activeGoals,
                 &m_activeGoalsSub);
        m_activeGoalsSub->setStyleSheet(
            QStringLiteral("color: %1; background: transparent; border: none; font-size: 11px;")
                .arg(kLabelGray().name()));
        m_activeGoalsSub->setText(QStringLiteral("今日进行"));
    }
    col->addLayout(cardsGrid);
    col->addSpacing(4); // 4 + 两侧阴影余量 6+6 = 与原 16px 间距一致

    // 活动日历
    {
        auto *card = statCard();
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding);
        cardLayout->setSpacing(16);
        auto *title_ = textLabel(QStringLiteral("活动日历"), 15, Theme::current().textPrimary, true);
        title_->setAlignment(Qt::AlignLeft);
        cardLayout->addWidget(title_);
        m_heatmap = new HeatmapWidget;
        cardLayout->addWidget(m_heatmap, 0, Qt::AlignCenter);

        // 图例：碎片 + 7 渐变色块 + 番茄
        auto *legend = new QHBoxLayout;
        legend->setAlignment(Qt::AlignCenter);
        legend->setSpacing(0);
        auto *fragLabel = textLabel(QStringLiteral("碎片"), 11, kTeal());
        fragLabel->setStyleSheet(
            QStringLiteral("color: %1; background: transparent; border: none; margin-right: 4px;")
                .arg(kTeal().name()));
        legend->addWidget(fragLabel);
        for (int i = 0; i < 7; ++i) {
            const int fMin = (6 - i) * 60;
            const int pMin = i * 60;
            auto *block = new QFrame;
            block->setFixedSize(14, 14);
            block->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 3px;")
                                     .arg(blendActivityColor(pMin, fMin).name()));
            legend->addWidget(block);
            auto *spacer = new QSpacerItem(4, 1, QSizePolicy::Fixed, QSizePolicy::Minimum);
            legend->addSpacerItem(spacer);
        }
        auto *pomoLabel = textLabel(QStringLiteral("番茄"), 11, kOrange());
        pomoLabel->setStyleSheet(
            QStringLiteral("color: %1; background: transparent; border: none; margin-left: 4px;")
                .arg(kOrange().name()));
        legend->addWidget(pomoLabel);
        cardLayout->addLayout(legend);
        col->addWidget(card);
        col->addSpacing(4); // 4 + 两侧阴影余量 6+6 = 与原 16px 间距一致
    }

    // 本周趋势
    {
        auto *card = statCard();
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding);
        cardLayout->setSpacing(16);
        cardLayout->addWidget(textLabel(QStringLiteral("本周趋势"), 15, Theme::current().textPrimary, true));
        m_weeklyBars = new WeeklyBarsWidget;
        cardLayout->addWidget(m_weeklyBars, 0, Qt::AlignCenter);
        col->addWidget(card);
        col->addSpacing(4); // 4 + 两侧阴影余量 6+6 = 与原 16px 间距一致
    }

    // 数据汇总
    {
        auto *card = statCard();
        auto *cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding,
                                        kShadowMargin + kCardPadding);
        cardLayout->setSpacing(16);
        cardLayout->addWidget(textLabel(QStringLiteral("数据汇总"), 15, Theme::current().textPrimary, true));
        auto *grid = new QGridLayout;
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(16);

        const auto makeSummary = [this, grid](int row, int colIndex, const QString &title,
                                              const QColor &color, const QString &unit,
                                              QLabel **valueSlot, QLabel **subSlot) {
            auto *item = new QWidget;
            Theme::setTransparentBackground(item);
            auto *itemLayout = new QVBoxLayout(item);
            itemLayout->setContentsMargins(0, 0, 0, 0);
            itemLayout->setSpacing(4);
            itemLayout->addWidget(textLabel(title, 12, Theme::current().textTertiary));
            QLabel *value = nullptr;
            itemLayout->addLayout(valueRow(&value, color, unit, 24));
            *valueSlot = value;
            auto *sub = textLabel(QString(), 11, Theme::current().textTertiary);
            *subSlot = sub;
            itemLayout->addWidget(sub);
            grid->addWidget(item, row, colIndex);
        };
        makeSummary(0, 0, QStringLiteral("本月累计"), kBlue(), QStringLiteral("小时"), &m_monthlyHours,
                    &m_monthlyHoursSub);
        makeSummary(0, 1, QStringLiteral("累计时长"), kPurple(), QStringLiteral("小时"), &m_totalHours,
                    &m_totalHoursSub);
        makeSummary(1, 0, QStringLiteral("累计个数"), kOrange(), QStringLiteral("个"), &m_totalSessions,
                    &m_totalSessionsSub);
        makeSummary(1, 1, QStringLiteral("日均时长"), kGreen(), QStringLiteral("小时"), &m_avgDailyHours,
                    &m_avgDailyHoursSub);
        m_monthlyHoursSub->setText(QStringLiteral("本月数据"));
        m_totalHoursSub->setText(QStringLiteral("自使用以来"));
        m_totalSessionsSub->setText(QStringLiteral("暂无数据"));
        m_avgDailyHoursSub->setText(QStringLiteral("平均每日专注"));
        cardLayout->addLayout(grid);
        col->addWidget(card);
    }
}

QPixmap StatsPage::grabFull() const
{
    if (m_content == nullptr) {
        return QPixmap();
    }
    QPixmap pixmap(m_content->size());
    pixmap.fill(Theme::current().background);
    QPainter painter(&pixmap);
    m_content->render(&painter);
    return pixmap;
}

void StatsPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // 首次显示、或隐藏期间数据变过：补一次；一直干净就不重复算。
    m_lastShowLoadMicros = 0;
    if (m_refreshGate.shouldRefreshOnShow()) {
        QElapsedTimer timer;
        timer.start();
        loadData();
        m_lastShowLoadMicros = timer.nsecsElapsed() / 1000;
    }
}

void StatsPage::onDataChanged()
{
    // 不可见时连查询都不做，只记脏；脏由下一次 showEvent 消费
    //（与 TimelineWindow 的 m_reloadPending、ReportWindow 的 isVisible() 同一口径）。
    if (m_refreshGate.onDataChanged(isVisible())) {
        loadData();
    }
}

qint64 StatsPage::prewarm()
{
    m_lastPrewarmMicros = 0;
    if (!m_refreshGate.isDirty()) {
        return 0; // 已经刷过（或用户先点开了这一页）：不重复解析
    }
    QElapsedTimer timer;
    timer.start();
    loadData();
    m_lastPrewarmMicros = timer.nsecsElapsed() / 1000;
    return m_lastPrewarmMicros;
}

void StatsPage::loadData()
{
    m_dateLabel->setText(QDate::currentDate().toString(QStringLiteral("yyyy年M月d日")));

    // 一次取回整份统计快照：句柄的加载与归还在仓库里，页面只面对值对象。
    // （此前这一段是 138 行、29 次 FFI 调用 + 手工 free，还混着一处清理写操作。）
    const StatsSnapshot snapshot = m_context.stats->stats();
    if (snapshot.heatCells.isEmpty() && snapshot.weeklyBars.isEmpty()) {
        m_refreshGate.markDirty(); // 核心加载失败：保留上一次画面，下次显示/变化再试
        return;
    }

    // 今日卡片
    m_todayPomodoros->setText(QString::number(snapshot.todayFocusSessions));
    applyDelta(m_todayPomodorosChange,
               statsDelta(snapshot.todayFocusSessions, snapshot.yesterdayFocusSessions,
                          StatsDeltaKind::Count));

    const double todayHours = secondsToHours(snapshot.todayFocusSeconds);
    const double yesterdayHours = secondsToHours(snapshot.yesterdayFocusSeconds);
    m_todayHours->setText(formatHours(todayHours));
    applyDelta(m_todayHoursChange, statsDelta(todayHours, yesterdayHours, StatsDeltaKind::Hours));

    m_todayFragments->setText(QString::number(snapshot.todayFragmentSessions));
    applyDelta(m_todayFragmentsChange,
               statsDelta(snapshot.todayFragmentSessions, snapshot.yesterdayFragmentSessions,
                          StatsDeltaKind::Count));

    const double todayFragHours = secondsToHours(snapshot.todayFragmentSeconds);
    const double yesterdayFragHours = secondsToHours(snapshot.yesterdayFragmentSeconds);
    m_todayFragmentHours->setText(formatHours(todayFragHours));
    applyDelta(m_todayFragmentHoursChange,
               statsDelta(todayFragHours, yesterdayFragHours, StatsDeltaKind::Hours));

    m_streakDays->setText(QString::number(snapshot.streakDays));

    // 进行目标：今日活动目标数 + 名称副标题（超 20 字省略）
    m_activeGoals->setText(QString::number(snapshot.activities.size()));
    QStringList names;
    QStringList details;
    for (const StatsActivity &activity : snapshot.activities) {
        names << activity.goalTitle;
        details << QStringLiteral("  %1   %2  %3")
                       .arg(activity.goalTitle,
                            activity.pomodoroCount > 0
                                ? QStringLiteral("🍅%1").arg(activity.pomodoroCount)
                                : QString(),
                            activity.fragmentCount > 0
                                ? QStringLiteral("🧩%1").arg(activity.fragmentCount)
                                : QString());
    }
    if (!snapshot.activities.isEmpty()) {
        QString joined = names.join(QStringLiteral("、"));
        if (joined.size() > 20) {
            joined = joined.left(20) + QStringLiteral("…");
        }
        m_activeGoalsSub->setText(joined);
        m_activeGoalsSub->setToolTip(details.join(QLatin1Char('\n')));
    } else {
        m_activeGoalsSub->setText(QStringLiteral("今日无进行目标"));
        m_activeGoalsSub->setToolTip(QString());
    }

    // 热力图：把仓库的快照行映射成控件要的格子（日期在仓库里已经由纪元天数换算好）
    QVector<HeatmapWidget::Cell> cells;
    cells.reserve(snapshot.heatCells.size());
    for (const StatsHeatCell &source : snapshot.heatCells) {
        HeatmapWidget::Cell cell;
        cell.date = source.date;
        cell.focusSessions = source.focusSessions;
        cell.focusSeconds = source.focusSeconds;
        cell.fragmentSessions = source.fragmentSessions;
        cell.fragmentSeconds = source.fragmentSeconds;
        cell.completedGoals = source.completedGoals;
        cells.append(cell);
    }
    m_heatmap->setCells(cells);

    // 周柱图
    QVector<WeeklyBarsWidget::DayBar> bars;
    bars.reserve(snapshot.weeklyBars.size());
    for (const StatsWeeklyBar &source : snapshot.weeklyBars) {
        WeeklyBarsWidget::DayBar bar;
        bar.pomSeconds = source.focusSeconds;
        bar.fragmentSeconds = source.fragmentSeconds;
        bars.append(bar);
    }
    m_weeklyBars->setBars(bars);

    // 数据汇总
    const double monthHours =
        secondsToHours(snapshot.monthFocusSeconds + snapshot.monthFragmentSeconds);
    m_monthlyHours->setText(formatHours(monthHours));
    m_monthlyHoursSub->setText(QStringLiteral("番茄 %1h · 碎片 %2h")
                                   .arg(formatHours(secondsToHours(snapshot.monthFocusSeconds)),
                                        formatHours(secondsToHours(snapshot.monthFragmentSeconds))));

    const double totalHoursAll =
        secondsToHours(snapshot.totalFocusSeconds + snapshot.totalFragmentSeconds);
    m_totalHours->setText(formatHours(totalHoursAll));

    const int totalCount = snapshot.totalFocusSessions + snapshot.totalFragmentSessions;
    m_totalSessions->setText(QString::number(totalCount));
    m_totalSessionsSub->setText(QStringLiteral("番茄 %1个 · 碎片 %2个")
                                    .arg(snapshot.totalFocusSessions)
                                    .arg(snapshot.totalFragmentSessions));

    const int activeDays = snapshot.activeDays;
    m_avgDailyHours->setText(formatHours(activeDays > 0 ? totalHoursAll / activeDays : 0.0));
    m_avgDailyHoursSub->setText(activeDays > 0 ? QStringLiteral("基于 %1 个活跃天").arg(activeDays)
                                               : QStringLiteral("暂无数据"));
    m_refreshGate.markClean();
}

} // namespace jiwei
