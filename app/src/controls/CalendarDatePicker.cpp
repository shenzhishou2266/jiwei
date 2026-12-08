#include "CalendarDatePicker.h"

#include "VectorIcon.h"
#include "theme/Theme.h"

#include <QDateTime>
#include <QFile>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTextStream>
#include <QVBoxLayout>
namespace jiwei
{
namespace
{
// 卡片尺寸与内部几何（宽 320 + 两侧 8 内边距放得下 7×44 日格，
// 头部 60 / 星期行 32 / 日格 38 / 底部"今天"行 50）。
//
// 差异说明：日历网格固定 6 行（32 + 6×38），只有约 1/5 的月份真的用到第 6 行，
// 其余月份最后一行下方就白留 38——加上底部行自身的高度，日期区与"今天"之间会出现约 90 的空档。
// 这里按"本月实际用到的行数"收缩日格区（最少 5 行，避免 2 月出现 4 行的跳动），
// 卡片高度随之变化（5 行 332 / 6 行 370）。
constexpr int kPopupW = 324;
constexpr int kMinDayRows = 5;
constexpr int kMaxDayRows = 6;
constexpr int kGridX = 8;             // 日格区左边距
constexpr int kCellW = 44;
constexpr int kCellH = 38;
constexpr int kHeaderH = 60;
constexpr int kWeekRowH = 32;
constexpr int kFooterH = 50;

constexpr const char *kChevronLeft =
    "M15.41,16.58L10.83,12L15.41,7.41L14,6L8,12L14,18L15.41,16.58Z";
constexpr const char *kChevronRight =
    "M8.59,16.58L13.17,12L8.59,7.41L10,6L16,12L10,18L8.59,16.58Z";

/// 该月需要的日格行数（固定 6 行，这里按真实行数收缩，最少 kMinDayRows）。
int dayRowsFor(const QDate &month)
{
    const QDate first(month.year(), month.month(), 1);
    const int rows = (int(first.dayOfWeek() % 7) + first.daysInMonth() + 6) / 7;
    return qBound(kMinDayRows, rows, kMaxDayRows);
}

/// 卡片高度随日格行数变化（60 + 32 + 6×38 + 50，这里把 6×38 换成实际行数）。
int popupHeightFor(int dayRows)
{
    return kHeaderH + kWeekRowH + dayRows * kCellH + kFooterH;
}

// 日格圆角矩形（日格圆角 8，单元 44x38 内缩 3）
QRectF dayCellRect(int row, int col)
{
    return QRectF(kGridX + col * kCellW + 3, kHeaderH + kWeekRowH + row * kCellH + 3,
                  kCellW - 6, kCellH - 6);
}

// 月历弹窗：Qt::Popup（点击外部自动关闭），圆角窗口遮罩 + 1px 描边
// （与 GoalSelectionMenu 同一套窗口方案，不依赖透明合成）。
class CalendarPopup : public QWidget
{
public:
    CalendarPopup(CalendarDatePicker *owner)
        : QWidget(nullptr, Qt::Popup | Qt::NoDropShadowWindowHint)
        , m_owner(owner)
    {
        // 尺寸与"今天"的落点都在 openFor() 里按当月行数定（构造函数里 m_month 还没定）
        setFixedSize(kPopupW, popupHeightFor(kMaxDayRows));
        setMouseTracking(true);

        // 月份导航（导航按钮样式：36x36 圆角 8，悬停 HoverColor）
        const auto makeNav = [this](const char *iconPath, auto slot) {
            auto *button = new QPushButton(this);
            button->setFixedSize(36, 36);
            button->setIconSize(QSize(14, 14));
            setThemedIcon(button, QString::fromUtf8(iconPath), ThemeColor::TextSecondary, 14);
            button->setCursor(Qt::PointingHandCursor);
            button->setStyleSheet(QStringLiteral(
                "QPushButton { background-color: transparent; border: none; border-radius: 8px; }"
                "QPushButton:hover { background-color: %1; }")
                                      .arg(Theme::current().hoverColor.name()));
            connect(button, &QPushButton::clicked, this, slot);
            return button;
        };
        m_prevButton = makeNav(kChevronLeft, [this]() { shiftMonth(-1); });
        m_nextButton = makeNav(kChevronRight, [this]() { shiftMonth(1); });

        // 底部"今天"（今日按钮样式：强调色文字、悬停 HoverColor）
        m_todayButton = new QPushButton(QStringLiteral("今天"), this);
        m_todayButton->setFixedSize(60, 36);
        m_todayButton->setCursor(Qt::PointingHandCursor);
        QFont todayFont = m_todayButton->font();
        todayFont.setPixelSize(13);
        todayFont.setWeight(QFont::Medium);
        m_todayButton->setFont(todayFont);
        m_todayButton->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: transparent; border: none;"
            " border-radius: 8px; color: %1; }"
            "QPushButton:hover { background-color: %2; }")
                                         .arg(Theme::current().accentColor.name(),
                                              Theme::current().hoverColor.name()));
        connect(m_todayButton, &QPushButton::clicked, this, [this]() { pick(QDate::currentDate()); });

        m_fontHeader = font();
        m_fontHeader.setPixelSize(18);
        m_fontHeader.setWeight(QFont::DemiBold);
        m_fontWeek = font();
        m_fontWeek.setPixelSize(12);
        m_fontWeek.setWeight(QFont::Medium);
        m_fontDay = font();
        m_fontDay.setPixelSize(14);
        m_fontDay.setWeight(QFont::Medium);

        // 子控件定位（头部网格 48/*/48 与底部 50 行）：
        // 左右导航居中于两侧 48 列，"今天"居中于底部行；底部行贴卡片底（按当前设计），
        // 所以 5 行月份里"今天"上方会留出一行的空档——这是固定 6 行布局的必要之恶，
        // 只是月份不需要第 6 行时卡片整体矮 38，不再是"日期区下面先空 38 再等 34"。
        m_prevButton->move(6, (kHeaderH - 36) / 2);
        m_nextButton->move(kPopupW - 48 + 6, (kHeaderH - 36) / 2);
        moveTodayButton();
    }

    /// 调试用：直接切到某个月（核对 5/6 行月份的不同卡片高度）。
    /// 走的是真实的翻月路径（shiftMonth，与点"上月/下月"同一个函数）——直接把 m_month
    /// 赋值会把"翻月要不要重算高度与今天落点"这个缺陷掩盖掉，量不出来。
    void debugSetMonth(QDate month)
    {
        const QDate target(month.year(), month.month(), 1);
        const int diff = (target.year() - m_month.year()) * 12 + (target.month() - m_month.month());
        if (diff != 0) {
            shiftMonth(diff);
        }
    }

    /// 当前显示的月份（调试报数用）。
    QDate shownMonth() const { return m_month; }

    /// 当前月份实际用到的日格行数。
    int dayRows() const { return dayRowsFor(m_month); }

    /// "今天"落在底部行居中（底部行高度 kFooterH，贴卡片底）。
    void moveTodayButton()
    {
        m_todayButton->move((kPopupW - m_todayButton->width()) / 2,
                            popupHeightFor(dayRows()) - kFooterH + (kFooterH - 36) / 2);
    }

    /// 打开并定位到 date 所在月份；selected 用于高亮。
    void openFor(QDate selected)
    {
        m_selected = selected;
        m_hoverCell = -1;
        m_month = selected.isValid() ? QDate(selected.year(), selected.month(), 1)
                                     : QDate(QDate::currentDate().year(),
                                             QDate::currentDate().month(), 1);
        // 行数随月份变化（5 行月份比 6 行月份矮 38），高度与"今天"的落点都要跟着重算
        setFixedSize(kPopupW, popupHeightFor(dayRows()));
        moveTodayButton();
        positionBelowOwner();
        show();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        // 卡片：CardBackground + 1px 描边 + 圆角 16
        painter.setPen(QPen(Theme::current().borderColor, 1));
        painter.setBrush(Theme::current().cardBackground);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 16, 16);

        // 头部：年 + 月（18 半粗，间隔 8）
        painter.setPen(Theme::current().textPrimary);
        painter.setFont(m_fontHeader);
        const QString year = QString::number(m_month.year());
        const QString month = QString::number(m_month.month()) + QStringLiteral("月");
        const int yearW = QFontMetrics(m_fontHeader).horizontalAdvance(year);
        const int monthW = QFontMetrics(m_fontHeader).horizontalAdvance(month);
        const int center = kPopupW / 2;
        painter.drawText(QRect(center - 4 - yearW, 0, yearW, kHeaderH),
                         Qt::AlignRight | Qt::AlignVCenter, year);
        painter.drawText(QRect(center + 4, 0, monthW, kHeaderH),
                         Qt::AlignLeft | Qt::AlignVCenter, month);

        // 星期行（日..六，12 Medium TextTertiary，44 宽居中）
        painter.setPen(Theme::current().textTertiary);
        painter.setFont(m_fontWeek);
        const QStringList weekNames = {QStringLiteral("日"), QStringLiteral("一"), QStringLiteral("二"),
                                       QStringLiteral("三"), QStringLiteral("四"), QStringLiteral("五"),
                                       QStringLiteral("六")};
        for (int col = 0; col < 7; ++col) {
            painter.drawText(QRect(kGridX + col * kCellW, kHeaderH, kCellW, kWeekRowH),
                             Qt::AlignCenter, weekNames.at(col));
        }

        // 日格：仅渲染当月日期（渲染日历语义）
        const QDate first(m_month.year(), m_month.month(), 1);
        const int daysInMonth = first.daysInMonth();
        const int firstWeekday = int(first.dayOfWeek() % 7); // 周日=0
        const QDate today = QDate::currentDate();
        const QColor accent = Theme::current().accentColor;
        for (int day = 1; day <= daysInMonth; ++day) {
            const int index = firstWeekday + day - 1;
            const int row = index / 7;
            const int col = index % 7;
            const QDate date(m_month.year(), m_month.month(), day);
            const QRectF cell = dayCellRect(row, col);
            const bool selected = date == m_selected;
            const bool isToday = date == today;
            const bool hovered = index == m_hoverCell;

            painter.setPen(Qt::NoPen);
            if (selected) {
                painter.setBrush(accent);
                painter.drawRoundedRect(cell, 8, 8);
            } else if (hovered) {
                painter.setBrush(Theme::current().hoverColor);
                painter.drawRoundedRect(cell, 8, 8);
            }

            if (selected) {
                painter.setPen(Qt::white);
            } else if (isToday) {
                // 今日未选中：强调色描边 + 强调色文字（今日标记）
                painter.setPen(QPen(accent, 2));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(cell, 8, 8);
                painter.setPen(accent);
            } else {
                painter.setPen(Theme::current().textPrimary);
            }
            painter.setFont(m_fontDay);
            painter.drawText(cell, Qt::AlignCenter, QString::number(day));
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const int cell = cellAt(event->position());
        if (cell != m_hoverCell) {
            m_hoverCell = cell;
            update();
        }
        QWidget::mouseMoveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            const int cell = cellAt(event->position());
            if (cell >= 0) {
                const QDate first(m_month.year(), m_month.month(), 1);
                const int day = cell - int(first.dayOfWeek() % 7) + 1;
                if (day >= 1 && day <= first.daysInMonth()) {
                    pick(QDate(m_month.year(), m_month.month(), day));
                    return;
                }
            }
        }
        QWidget::mousePressEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        if (m_hoverCell != -1) {
            m_hoverCell = -1;
            update();
        }
        QWidget::leaveEvent(event);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        // 圆角窗口遮罩（与 GoalSelectionMenu 相同方案）
        QPainterPath path;
        path.addRoundedRect(QRectF(rect()), 16, 16);
        setMask(path.toFillPolygon().toPolygon());
    }

private:
    int cellAt(const QPointF &pos) const
    {
        const qreal x = pos.x() - kGridX;
        const qreal y = pos.y() - kHeaderH - kWeekRowH;
        if (x < 0 || y < 0) {
            return -1;
        }
        const int col = int(x / kCellW);
        const int row = int(y / kCellH);
        if (col > 6 || row > 5) {
            return -1;
        }
        return row * 7 + col;
    }

    void pick(QDate date)
    {
        m_selected = date;
        m_owner->applyPickedDate(date);
        close();
    }

    void shiftMonth(int months)
    {
        m_month = m_month.addMonths(months);
        m_hoverCell = -1;
        // 行数随月份变化（5 行月份卡片高 332、6 行 370）：翻月后卡片高度与"今天"的落点
        // 必须一起重算。只 update() 不重算的话，从 5 行月份翻到 6 行月份时卡片仍是 332
        // 高，最后一行日格（底边 320）正好被"今天"按钮（289~325）压住——点 29/30/31 号
        // 实际会命中"今天"；反向翻月则"今天"下方多留 38 空档。
        setFixedSize(kPopupW, popupHeightFor(dayRows()));
        moveTodayButton();
        update();
    }

    // 定位：优先与按钮左对齐；超出宿主窗口右缘则右对齐；再不行贴窗口左缘
    // （三段逻辑）
    void positionBelowOwner()
    {
        QWidget *host = m_owner->window();
        const QPoint anchor = m_owner->mapTo(host, QPoint(0, 0));
        const QPoint hostGlobal = host->mapToGlobal(QPoint(0, 0));
        const int hostW = host->width();

        int offsetX = 0; // 左对齐
        if (anchor.x() + kPopupW > hostW) {
            if (anchor.x() + m_owner->width() - kPopupW >= 0) {
                offsetX = m_owner->width() - kPopupW; // 右对齐
            } else {
                offsetX = -anchor.x(); // 贴窗口左缘
            }
        }
        QPoint global = hostGlobal + QPoint(anchor.x() + offsetX, anchor.y() + m_owner->height() + 4);
        move(global);
    }

    CalendarDatePicker *m_owner = nullptr;
    QPushButton *m_prevButton = nullptr;
    QPushButton *m_nextButton = nullptr;
    QPushButton *m_todayButton = nullptr;
    QDate m_month;    // 当月首日
    QDate m_selected;
    int m_hoverCell = -1;
    QFont m_fontHeader;
    QFont m_fontWeek;
    QFont m_fontDay;
};
} // namespace

CalendarDatePicker::CalendarDatePicker(QWidget *parent)
    : QPushButton(parent)
{
    // 选择按钮样式由内容撑高（字号 14 + 内边距 14,10 ≈ 40）；调用方可覆盖宽度。
    // 高度收一档到 kDatePickerHeight（36）：时间线那一行的筛选/搜索/重置都是 32，
    // 40 的选择器在 120 宽下显得又高又胖。
    setFixedSize(180, kDatePickerHeight);
    setCursor(Qt::PointingHandCursor);
    connect(this, &QPushButton::clicked, this, [this]() { showCalendar(); });
    // 自绘取色在 paintEvent 现取；换主题主动重绘一次
    Theme::onThemeChanged(this, [this]() { update(); });
}

void CalendarDatePicker::setSelectedDate(QDate date)
{
    m_date = date;
    update();
}

void CalendarDatePicker::showCalendar()
{
    // 展开/收起日历：已展开就不再展开（收起由 mousePressEvent 负责，
    // 那里要抢在基类的 clicked 之前处理，否则"点一下展开、再点一下又展开"）
    if (popupVisible()) {
        return;
    }
    auto *popup = new CalendarPopup(this);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->installEventFilter(this); // 记下它被隐藏的时刻（见 mousePressEvent）
    m_popup = popup;
    popup->openFor(m_date);
}

bool CalendarDatePicker::popupVisible() const
{
    return m_popup != nullptr && m_popup->isVisible();
}

bool CalendarDatePicker::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_popup && event->type() == QEvent::Hide) {
        m_popupHiddenAt = QDateTime::currentMSecsSinceEpoch();
    }
    return QPushButton::eventFilter(watched, event);
}

void CalendarDatePicker::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        // 情况一：弹窗还开着，这次按下就是"收起"（不再走基类 → 不会发 clicked → 不会重开）
        if (popupVisible()) {
            m_popup->close();
            event->accept();
            return;
        }
        // 情况二：Qt 已经因为"点击弹窗外部"把弹窗关掉了，但那次点击仍会照常投递给本按钮，
        // 紧接着的 clicked 会立刻重新展开。这里用一个很短的时间窗把这次点击吃掉——它就是
        // 刚才那一下"收起"。超过时间窗（用户真的又点了一次）按正常展开处理。
        constexpr qint64 kJustClosedMs = 250;
        if (m_popupHiddenAt > 0
            && QDateTime::currentMSecsSinceEpoch() - m_popupHiddenAt <= kJustClosedMs) {
            m_popupHiddenAt = 0;
            event->accept();
            return;
        }
    }
    QPushButton::mousePressEvent(event);
    // 未展开时基类照常处理，随后的 clicked 会调用 showCalendar() 展开
}

void CalendarDatePicker::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    // 选择按钮样式：圆角 10、1px 边框、悬停 #9CA3AF、按下 HoverColor
    const bool down = isDown();
    painter.setPen(QPen(down ? Theme::current().borderColor : Theme::color(ThemeColor::Gray400), 1));
    painter.setBrush(down ? Theme::current().hoverColor : Theme::current().cardBackground);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

    // 内容只有日期文本本身，水平居中。
    //
    // 这里去掉了下拉箭头：日期选择器本身就是"点一下弹日历"的按钮，箭头不提供额外信息，
    // 在 120 宽的时间线选择器里还占掉 14（8 间距 + 6 箭头），把日期挤到只能缩字号。
    // 去掉之后同样的字号下日期能完整显示，观感也更干净。
    QFont textFont = font();
    textFont.setPixelSize(14);
    textFont.setBold(true);
    const QString text = m_date.isValid() ? m_date.toString(QStringLiteral("yyyy年MM月dd日"))
                                          : QStringLiteral("选择日期");
    const int contentLimit = width() - 8; // 两侧各留 4
    for (int pixelSize = 14; pixelSize > 9; --pixelSize) {
        textFont.setPixelSize(pixelSize);
        if (QFontMetrics(textFont).horizontalAdvance(text) <= contentLimit) {
            break;
        }
    }
    painter.setFont(textFont);
    painter.setPen(m_date.isValid() ? Theme::current().textPrimary
                                    : Theme::current().textTertiary);
    painter.drawText(rect(), Qt::AlignCenter, text);
}

void CalendarDatePicker::applyPickedDate(QDate date)
{
    if (m_date == date) {
        return;
    }
    m_date = date;
    update();
    emit dateChanged(date);
}

void CalendarDatePicker::clear()
{
    // 清除把选中日期置空；只有值真的变化时值变化回调才发事件
    if (!m_date.isValid()) {
        return;
    }
    m_date = QDate();
    update();
    emit dateChanged(m_date);
}

void CalendarDatePicker::debugDumpCalendar(const QString &pngFile, const QString &textFile,
                                           QDate month)
{
    showCalendar();
    QWidget *popup = m_popup;
    if (popup == nullptr) {
        return;
    }
    // 指定月份时切到那个月（核对 6 行月份的卡片高度与"今天"落点）
    auto *calendar = dynamic_cast<CalendarPopup *>(popup);
    if (month.isValid() && calendar != nullptr) {
        calendar->debugSetMonth(month);
    }
    popup->grab().save(pngFile);

    QFile out(textFile);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    // 按弹窗**当前实际显示**的月份报数（可能是调试指定的月份，不要拿当月去算）
    const QDate shownMonth = calendar != nullptr ? calendar->shownMonth() : QDate::currentDate();
    const int usedRows = dayRowsFor(shownMonth);
    const int gridBottom = kHeaderH + kWeekRowH + usedRows * kCellH;
    const int footerTop = popupHeightFor(usedRows) - kFooterH;
    const int todayTop = footerTop + (kFooterH - 36) / 2;
    stream << "popup=" << popup->width() << "x" << popup->height() << "\n";
    stream << "headerH=" << kHeaderH << " weekRowH=" << kWeekRowH << " cell=" << kCellW << "x"
           << kCellH << " footerH=" << kFooterH << "\n";
    stream << "daysRows=" << usedRows << "\n";
    stream << "gridTop=" << (kHeaderH + kWeekRowH) << " gridBottom=" << gridBottom << "\n";
    stream << "lastUsedRowBottom=" << gridBottom << "（最后一行日格的底边）\n";    const QList<QPushButton *> buttons = popup->findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        const QPoint pos = button->mapTo(popup, QPoint(0, 0));
        stream << "button=" << button->text() << " " << pos.x() << "," << pos.y() << " "
               << button->width() << "x" << button->height() << "\n";
    }
    stream << "todayTop=" << todayTop << " 日期末行到今天的间距=" << (todayTop - gridBottom)
           << "（= 底部行 16 上内边距 + 居中余量 7；卡片高度按 " << usedRows
           << " 行收缩，行数用满时两者相接）\n";
    stream.flush();
    out.close();
}

} // namespace jiwei
