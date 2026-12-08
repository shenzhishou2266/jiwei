#include "windows/BoardSourceRail.h"

#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "controls/HoverEffects.h"
#include "controls/PanelHandle.h"
#include "theme/Theme.h"
#include "windows/BoardSourceModel.h"
#include "windows/BoardSourceRows.h"
#include "windows/BoardTypography.h"
#include "windows/TimelineRows.h"

namespace jiwei
{

namespace
{

const BoardSourceRowMetrics &rowMetrics()
{
    static const BoardSourceRowMetrics metrics = []() {
        BoardSourceRowMetrics value;
        value.titleHeight = QFontMetrics(board_type::font(board_type::kBody)).height();
        value.metaHeight = QFontMetrics(board_type::font(board_type::kLabel)).height();
        value.badgeHeight = QFontMetrics(board_type::font(board_type::kMicro)).height();
        return value;
    }();
    return metrics;
}

/// 只画视口里那几行；行高与各块矩形读 `BoardSourceRows.h` 的同一份口径。
class BoardSourceDelegate final : public QStyledItemDelegate
{
    Q_OBJECT

public:
    explicit BoardSourceDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        const bool onBoard = index.data(BoardSourceModel::OnBoardRole).toBool();
        return QSize(0, boardSourceRowHeight(onBoard, rowMetrics()));
    }

    QRect chipRectFor(const QRect &rowRect, bool onBoard) const
    {
        return boardSourceRowLayout(rowRect, onBoard, rowMetrics()).chip;
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        if (painter == nullptr || !index.isValid()) {
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const bool onBoard = index.data(BoardSourceModel::OnBoardRole).toBool();
        const BoardSourceRowLayout layout =
            boardSourceRowLayout(option.rect, onBoard, rowMetrics());

        if ((option.state & QStyle::State_MouseOver) != 0) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(Theme::color(ThemeColor::HoverColor));
            painter->drawRoundedRect(option.rect.adjusted(0, 1, 0, -1), 8, 8);
        }

        const QFont titleFont = board_type::font(board_type::kBody);
        const QFont metaFont = board_type::font(board_type::kLabel);
        const QFont badgeFont = board_type::font(board_type::kMicro);
        const QFont chipFont = board_type::font(board_type::kLabel, QFont::Medium);

        painter->setFont(titleFont);
        painter->setPen(Theme::color(ThemeColor::TextPrimary));
        painter->drawText(
            layout.title, Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(titleFont).elidedText(index.data(BoardSourceModel::TitleRole).toString(),
                                               Qt::ElideRight, layout.title.width()));

        painter->setFont(metaFont);
        painter->setPen(board_type::mutedInk());
        painter->drawText(
            layout.meta, Qt::AlignLeft | Qt::AlignVCenter,
            QFontMetrics(metaFont).elidedText(index.data(BoardSourceModel::MetaRole).toString(),
                                              Qt::ElideRight, layout.meta.width()));

        if (onBoard) {
            painter->setFont(badgeFont);
            painter->setPen(Theme::color(ThemeColor::AccentColor));
            painter->drawText(layout.badge, Qt::AlignLeft | Qt::AlignVCenter,
                              QStringLiteral("已在板上"));
        }

        const bool hovered = (option.state & QStyle::State_MouseOver) != 0;
        const QColor accent = Theme::color(ThemeColor::AccentColor);
        // 「＋ / 定位」常态是轻底色的胶囊，行悬停时才变成实心，避免每一行都顶着一块
        // 亮蓝色；「定位」只换描边色，不抢加卡片的注意力。
        QColor chipBackground;
        QColor chipText;
        if (onBoard) {
            chipBackground = hovered
                ? QColor(accent.red(), accent.green(), accent.blue(), 28)
                : Theme::color(ThemeColor::SecondaryBackground);
            chipText = hovered ? accent : Theme::color(ThemeColor::TextSecondary);
        } else {
            QColor tint = accent;
            tint.setAlpha(28);
            chipBackground = hovered ? accent : tint;
            chipText = hovered ? QColor(Qt::white) : accent;
        }
        painter->setPen(Qt::NoPen);
        painter->setBrush(chipBackground);
        painter->drawRoundedRect(layout.chip, 8, 8);
        painter->setFont(chipFont);
        painter->setPen(chipText);
        painter->drawText(layout.chip, Qt::AlignCenter,
                          onBoard ? QStringLiteral("定位") : QStringLiteral("＋"));

        painter->restore();
    }
};

} // namespace

/// 来源列表：只借 QListView 的视口/滚动/复用，行本身由 delegate 画。
class BoardSourceList final : public QListView
{
    Q_OBJECT

public:
    explicit BoardSourceList(QWidget *parent = nullptr)
        : QListView(parent)
    {
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, this));
        setSelectionMode(QAbstractItemView::SingleSelection);
        setSelectionBehavior(QAbstractItemView::SelectRows);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setDragEnabled(true);
        setDragDropMode(QAbstractItemView::DragOnly);
        setDefaultDropAction(Qt::CopyAction);
        setUniformItemSizes(false);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setMouseTracking(true);
        setSpacing(0);
        setStyleSheet(QStringLiteral("QListView { background:transparent; border:none; }"
                                     "QListView::item { background:transparent; }"));
        viewport()->setCursor(Qt::OpenHandCursor);
    }

signals:
    void chipActivated(int row);

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            const QModelIndex index = indexAt(event->pos());
            if (index.isValid() && chipRect(index).contains(event->pos())) {
                emit chipActivated(index.row());
                event->accept();
                return;
            }
        }
        QListView::mouseReleaseEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() == Qt::NoButton) {
            const QModelIndex index = indexAt(event->pos());
            const bool onChip = index.isValid() && chipRect(index).contains(event->pos());
            viewport()->setCursor(onChip ? Qt::PointingHandCursor : Qt::OpenHandCursor);
        }
        QListView::mouseMoveEvent(event);
    }

private:
    QRect chipRect(const QModelIndex &index) const
    {
        auto *delegate = qobject_cast<BoardSourceDelegate *>(itemDelegate());
        if (delegate == nullptr || !index.isValid()) {
            return QRect();
        }
        const bool onBoard = index.data(BoardSourceModel::OnBoardRole).toBool();
        return delegate->chipRectFor(visualRect(index), onBoard);
    }
};

BoardSourceRail::BoardSourceRail(QWidget *parent)
    : QWidget(parent)
{
    buildUi();
}

void BoardSourceRail::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(9);

    auto *titleRow = new QWidget(this);
    auto *titleRowLayout = new QHBoxLayout(titleRow);
    titleRowLayout->setContentsMargins(0, 0, 0, 0);
    titleRowLayout->setSpacing(6);
    auto *title = new QLabel(QStringLiteral("素材"), titleRow);
    title->setStyleSheet(QStringLiteral("color:%1;")
                             .arg(Theme::color(ThemeColor::TextPrimary).name()));
    board_type::apply(title, board_type::kSectionTitle, QFont::DemiBold);
    titleRowLayout->addWidget(title);
    titleRowLayout->addStretch(1);
    auto *collapse = makePanelCollapseButton(QStringLiteral("‹"), QStringLiteral("收起素材栏"),
                                             titleRow);
    connect(collapse, &QPushButton::clicked, this, &BoardSourceRail::collapseRequested);
    titleRowLayout->addWidget(collapse);
    layout->addWidget(titleRow);

    auto *hint = new QLabel(QStringLiteral("拖到画布或双击加入"), this);
    hint->setWordWrap(true);
    hint->setToolTip(QStringLiteral("同一来源只留一张卡；拖到画布上的位置由落点决定。"));
    hint->setStyleSheet(QStringLiteral("color:%1;")
                            .arg(board_type::mutedInk().name()));
    board_type::apply(hint, board_type::kLabel);
    layout->addWidget(hint);

    // 三个 tab 收进一条浅灰轨道里：选中项是白底描边的“滑块”，未选中是透明文字，
    // 比三个等宽灰字更像一组分段控件。
    auto *tabStack = new QWidget(this);
    Theme::setTransparentBackground(tabStack);
    auto *tabStackLayout = new QVBoxLayout(tabStack);
    tabStackLayout->setContentsMargins(0, 0, 0, 0);
    tabStackLayout->setSpacing(4);

    auto *tabTrack = new QFrame(tabStack);
    tabTrack->setObjectName(QStringLiteral("boardSourceTabs"));
    tabTrack->setStyleSheet(
        QStringLiteral("QFrame#boardSourceTabs { background:%1; border-radius:9px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name()));
    auto *tabs = new QHBoxLayout(tabTrack);
    tabs->setContentsMargins(3, 3, 3, 3);
    tabs->setSpacing(2);
    const QStringList tabNames = {QStringLiteral("时间线"), QStringLiteral("附件"),
                                  QStringLiteral("子目标")};
    for (int i = 0; i < tabNames.size(); ++i) {
        auto *button = new QPushButton(tabNames.at(i), tabTrack);
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(28);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                           " border-radius:7px; padding:0 4px; }"
                           "QPushButton:hover { background:%2; }"
                           "QPushButton:checked { background:%3; color:%4;"
                           " border:1px solid %5; }")
                .arg(board_type::mutedInk().name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextPrimary).name(),
                     Theme::color(ThemeColor::BorderColor).name()));
        board_type::apply(button, board_type::kControl, QFont::Medium);
        connect(button, &QPushButton::clicked, this, [this, i]() { setActiveTab(i); });
        m_tabs.append(button);
        tabs->addWidget(button, 1);
    }
    tabStackLayout->addWidget(tabTrack);

    // 时间线 tab 的次级分类：全部 / 记录 / 思考 / 决策 / 系统。档位与文字都读
    // `TimelineRows.h` 的同一份口径（系统是 0，不能拿编号当按钮下标）；它只筛时间线，
    // 切到附件 / 子目标时整条收起。
    m_kindTrack = new QFrame(tabStack);
    m_kindTrack->setObjectName(QStringLiteral("boardSourceKinds"));
    m_kindTrack->setStyleSheet(
        QStringLiteral("QFrame#boardSourceKinds { background:%1; border-radius:8px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name()));
    auto *kinds = new QHBoxLayout(m_kindTrack);
    kinds->setContentsMargins(2, 2, 2, 2);
    kinds->setSpacing(2);
    for (int i = 0; i < kFilterKindCount; ++i) {
        const int kind = kFilterKinds[i];
        auto *button = new QPushButton(timelineKindLabel(kind), m_kindTrack);
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(24);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                           " border-radius:6px; padding:0 2px; }"
                           "QPushButton:hover { background:%2; }"
                           "QPushButton:checked { background:%3; color:%4;"
                           " border:1px solid %5; }")
                .arg(board_type::mutedInk().name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextPrimary).name(),
                     Theme::color(ThemeColor::BorderColor).name()));
        board_type::apply(button, board_type::kLabel,
                          kind == m_kindFilter ? QFont::DemiBold : QFont::Medium);
        button->setChecked(kind == m_kindFilter);
        connect(button, &QPushButton::clicked, this,
                [this, kind]() { setTimelineKindFilter(kind); });
        m_kindTabs.append(button);
        kinds->addWidget(button, 1);
    }
    tabStackLayout->addWidget(m_kindTrack);
    m_kindTrack->setVisible(m_activeTab == 0);

    layout->addWidget(tabStack);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索来源…"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:7px; padding:5px 9px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    board_type::apply(m_searchEdit, board_type::kControl);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_searchDebounce.setText(text.trimmed());
    });
    layout->addWidget(m_searchEdit);

    m_noticeLabel = new QLabel(this);
    m_noticeLabel->setWordWrap(true);
    m_noticeLabel->setVisible(false);
    m_noticeLabel->setStyleSheet(QStringLiteral("color:%1;")
                                     .arg(Theme::color(ThemeColor::StatusRed).name()));
    board_type::apply(m_noticeLabel, board_type::kLabel);
    layout->addWidget(m_noticeLabel);

    m_model = new BoardSourceModel(this);
    m_list = new BoardSourceList(this);
    m_list->setModel(m_model);
    m_list->setItemDelegate(new BoardSourceDelegate(m_list));
    connect(m_list, &QListView::doubleClicked, this,
            [this](const QModelIndex &index) { activateAt(index.row()); });
    connect(m_list, &BoardSourceList::chipActivated, this,
            [this](int row) { activateAt(row); });
    layout->addWidget(m_list, 1);

    m_emptyLabel = new QLabel(this);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_emptyLabel->setStyleSheet(QStringLiteral("color:%1;")
                                    .arg(board_type::mutedInk().name()));
    board_type::apply(m_emptyLabel, board_type::kLabel);
    m_emptyLabel->setVisible(false);
    layout->addWidget(m_emptyLabel, 1);

    setActiveTab(0);
}

void BoardSourceRail::setSources(const QVector<TimelineEntrySnapshot> &entries,
                                 const QVector<GoalRow> &goals, const QString &goalId)
{
    if (m_model == nullptr) {
        return;
    }
    const int scroll = m_list != nullptr ? m_list->verticalScrollBar()->value() : 0;
    m_model->setSources(entries, goals, goalId);
    updateTabTexts();
    applyCurrentSearch();
    if (m_list != nullptr) {
        // 数据变化不该把用户正在看的那一段甩回顶部；行数变少时由滚动条自己夹住。
        m_list->doItemsLayout();
        m_list->verticalScrollBar()->setValue(scroll);
    }
    updateEmptyState();
}

void BoardSourceRail::setOnBoardKeys(const QSet<QString> &keys)
{
    if (m_model == nullptr) {
        return;
    }
    const int scroll = m_list != nullptr ? m_list->verticalScrollBar()->value() : 0;
    if (!m_model->setOnBoardKeys(keys)) {
        return;
    }
    if (m_list != nullptr) {
        // 只有当前 tab 里徽标真的变了的行才发过 dataChanged；但徽标会让行高变化，
        // 视图仍要重排一次。`layoutChanged` 在 5000 行上会把延迟布局与模型重置
        // 叠在一起（实测堆损坏），所以仍走显式 `doItemsLayout`。
        m_list->doItemsLayout();
        m_list->verticalScrollBar()->setValue(scroll);
    }
    updateEmptyState();
}

void BoardSourceRail::setNotice(const QString &notice)
{
    if (m_notice == notice) {
        return;
    }
    m_notice = notice;
    m_noticeLabel->setText(notice);
    m_noticeLabel->setVisible(!notice.isEmpty());
}

void BoardSourceRail::setActiveTab(int index)
{
    m_activeTab = qBound(0, index, int(m_tabs.size()) - 1);
    for (int i = 0; i < m_tabs.size(); ++i) {
        m_tabs.at(i)->setChecked(i == m_activeTab);
        board_type::apply(m_tabs.at(i), board_type::kControl,
                          i == m_activeTab ? QFont::DemiBold : QFont::Medium);
    }
    if (m_kindTrack != nullptr) {
        // 分类只属于时间线；附件 / 子目标没有这一层。
        m_kindTrack->setVisible(m_activeTab == BoardSourceModel::TimelineTab);
    }
    if (m_model != nullptr) {
        m_model->setTab(m_activeTab);
    }
    applyCurrentSearch();
    if (m_list != nullptr) {
        m_list->scrollToTop();
    }
    updateEmptyState();
}

void BoardSourceRail::setTimelineKindFilter(int kind)
{
    if (kind != kAllKinds && timelineKindLabel(kind).isEmpty()) {
        return;
    }
    m_kindFilter = kind;
    for (int i = 0; i < m_kindTabs.size() && i < kFilterKindCount; ++i) {
        const bool active = kFilterKinds[i] == kind;
        m_kindTabs.at(i)->setChecked(active);
        board_type::apply(m_kindTabs.at(i), board_type::kLabel,
                          active ? QFont::DemiBold : QFont::Medium);
    }
    if (m_model != nullptr) {
        m_model->setEntryKindFilter(kind);
    }
    if (m_list != nullptr) {
        m_list->scrollToTop();
    }
    updateEmptyState();
}

int BoardSourceRail::visibleRowCount() const
{
    return m_model != nullptr ? m_model->rowCount() : 0;
}

void BoardSourceRail::applySearch()
{
    if (m_model == nullptr) {
        return;
    }
    m_model->setSearch(m_searchEdit != nullptr ? m_searchEdit->text().trimmed() : QString());
    if (m_list != nullptr) {
        m_list->scrollToTop();
    }
    updateEmptyState();
}

void BoardSourceRail::applyCurrentSearch()
{
    const QString text = m_searchEdit != nullptr ? m_searchEdit->text().trimmed() : QString();
    m_searchDebounce.cancelPending(text);
    if (m_model != nullptr) {
        m_model->setSearch(text);
    }
    updateEmptyState();
}

void BoardSourceRail::updateTabTexts()
{
    if (m_tabs.size() < 3 || m_model == nullptr) {
        return;
    }
    const QStringList names = {QStringLiteral("时间线"), QStringLiteral("附件"),
                               QStringLiteral("子目标")};
    for (int i = 0; i < m_tabs.size() && i < names.size(); ++i) {
        m_tabs.at(i)->setText(QStringLiteral("%1 %2").arg(names.at(i)).arg(m_model->tabCount(i)));
    }
}

void BoardSourceRail::updateEmptyState()
{
    if (m_list == nullptr || m_emptyLabel == nullptr) {
        return;
    }
    const int rows = m_model != nullptr ? m_model->rowCount() : 0;
    const bool empty = rows == 0;
    m_list->setVisible(!empty);
    m_emptyLabel->setVisible(empty);
    if (!empty) {
        return;
    }

    const QString search = m_searchEdit != nullptr ? m_searchEdit->text().trimmed() : QString();
    QString text;
    if (!search.isEmpty()) {
        text = QStringLiteral("没有匹配「%1」的来源。").arg(search);
    } else if (m_activeTab == 0) {
        if (m_kindFilter != kAllKinds) {
            text = QStringLiteral("没有「%1」类的时间线记录。")
                       .arg(timelineKindLabel(m_kindFilter));
        } else {
            text = QStringLiteral("这个目标还没有时间线记录。");
        }
    } else if (m_activeTab == 1) {
        text = QStringLiteral("时间线里还没有附件。");
    } else {
        text = QStringLiteral("这个目标还没有子目标。");
    }
    m_emptyLabel->setText(text);
}

void BoardSourceRail::activateAt(int row)
{
    if (m_model == nullptr) {
        return;
    }
    const BoardSourceRef ref = m_model->refAt(row);
    if (boardSourceKey(ref).isEmpty()) {
        return;
    }
    emit sourceActivated(ref);
}

} // namespace jiwei

#include "BoardSourceRail.moc"
