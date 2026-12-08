#include "GoalsPage.h"

#include "GoalCard.h"
#include "audio/AudioService.h"
#include "pages/GoalMutationFlow.h"
#include "pages/GoalSelectionMenu.h"
#include "pages/GoalWriteAdapter.h"
#include "controls/ConfirmDialog.h"
#include "controls/HoverEffects.h"
#include "controls/ScrollSurface.h"
#include "goals_dialogs.h"
#include "probes/GoalsProbes.h" // 探针面（friend；ADR-0038）：这里只留 if (m_probes) 挂载点
#include "session/SessionRegistry.h"
#include "theme/Theme.h"
#include "windows/TimelineWindow.h"
#include "data/BoardStore.h"
#include "windows/BoardWindow.h"

#include <QElapsedTimer>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <optional>
#include <utility>

namespace jiwei
{
namespace
{
constexpr int kTabCount = 5; // 进行中/已完成/已失败/已搁置/全部

// 阴影卡片四周绘制余量（HoverCardFrame 内缩；同统计页 kShadowMargin）
constexpr int kShadowMargin = 6;

// 排序箭头：路径 M6,12L12,6L18,12（降序）/ M6,6L12,12L18,6（升序），
// 16x16、描边宽度 2、等比缩放（内容 12x6 → 放大为 16x8 居中）
QPixmap sortChevronIcon(bool up, const QColor &color, qreal dpr)
{
    const int size = 16;
    QPixmap pixmap(int(size * dpr), int(size * dpr));
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(dpr, dpr);
    QPen pen(color, 2.0 * 16.0 / 12.0); // 描边宽度按等比缩放放大
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    const QPointF points[3] = {
        up ? QPointF(0, 12) : QPointF(0, 4),
        QPointF(8, up ? 4 : 12),
        up ? QPointF(16, 12) : QPointF(16, 4),
    };
    painter.drawPolyline(points, 3);
    painter.end();
    pixmap.setDevicePixelRatio(dpr);
    return pixmap;
}
} // namespace

GoalsPage::GoalsPage(const AppContext &context, SessionRegistry &sessions, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_sessions(sessions)
    , m_cardPool(GoalCardPool<GoalCard>::Hooks{
          [this](const GoalRow &row, const QString &parentTitle) {
              return createCardForPool(row, parentTitle);
          },
          [this](GoalCard *card) { mountTopLevelCard(card); }})
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 0, 20, 20);
    layout->setSpacing(0);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    // 滚动槽常驻固定：滚动条出现与否都不改变内容位置（ThinScrollBar 轨道透明，
    // 不滚动时槽位不可见；细滚动条观感，但布局恒定）
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_scrollArea->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_scrollArea));
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // 内容列用 ScrollSurface（整块不透明页面底 + WA_OpaquePaintEvent）：目标多到需要滚动时，
    // 这样 Qt 才会走缓存位块搬移而不是每一步重画整页（原因见 ScrollSurface 的说明）。
    // 对象名同理不能叫 scrollContent——应用级样式表会把那个名字的控件强制成透明底。
    auto *content = new ScrollSurface;
    content->setObjectName(QStringLiteral("goalsScrollContent"));
    // 构造期**不挂进任何父级**（也不挂进滚动区）：一旦成为主窗树的一部分，`grab()` /
    // 样式 polish 仍会碰到隐藏子树里的 emoji。等首次显示 / 空闲预热由
    // `ensureContentAttached()` 交给 viewport（见 controls/GlyphWarmup.h）。
    m_content = content;
    // 内容列限宽 640 + 两侧阴影余量：卡片本体宽度仍是布局最大宽=640
    auto *contentWrap = new QHBoxLayout(content);
    contentWrap->setContentsMargins(0, 0, 0, 0);
    contentWrap->addStretch(1);
    auto *contentColumn = new QWidget(content);
    contentColumn->setMaximumWidth(640 + 2 * kShadowMargin);
    Theme::setTransparentBackground(contentColumn);
    auto *contentLayout = new QVBoxLayout(contentColumn);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);
    contentWrap->addWidget(contentColumn);
    contentWrap->addStretch(1);

    // 页头（标题 26px 居中 + 副标题）
    // 设计：外层网格外边距=20、标题外边距 0,24,0,4 → 标题上方共 44
    auto *headerTitle = new QLabel(QStringLiteral("志不立，天下无可成之事"));
    QFont headerFont = headerTitle->font();
    headerFont.setPixelSize(26);
    headerFont.setBold(true);
    headerTitle->setFont(headerFont);
    headerTitle->setAlignment(Qt::AlignCenter);
    headerTitle->setStyleSheet(QStringLiteral("color: %1;")
                                   .arg(Theme::current().textPrimary.name()));
    // 标题距顶部与统计页对齐（统计页 = 网格外边距 20 + 标题外边距 20；目标页原值 24）
    contentLayout->addSpacing(20 + 20);
    contentLayout->addWidget(headerTitle);

    auto *headerSubtitle = new QLabel(QStringLiteral("设定目标，记录每一段旅程"));
    QFont subtitleFont = headerSubtitle->font();
    subtitleFont.setPixelSize(13);
    headerSubtitle->setFont(subtitleFont);
    headerSubtitle->setAlignment(Qt::AlignCenter);
    headerSubtitle->setStyleSheet(QStringLiteral("color: %1;")
                                      .arg(Theme::current().textTertiary.name()));
    contentLayout->addSpacing(4);
    contentLayout->addWidget(headerSubtitle);

    // 操作按钮行（右对齐：全局目标 120x44 紫，添加目标 130x44 蓝）
    const auto pillButton = [](const QString &text, int width, const QColor &background) {
        auto *button = new HoverScaleButton;
        button->setText(text);
        button->setFixedSize(width, 44);
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: %1; color: white; border: none; border-radius: 22px;"
            " font-size: 12px; }")
                                  .arg(background.name()));
        return button;
    };
    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(14);
    // 列比卡片本体宽 2*kShadowMargin：行内缩 6 与卡片本体边缘对齐（下同）
    actionRow->setContentsMargins(kShadowMargin, 0, kShadowMargin, 0);
    actionRow->addStretch();
    auto *globalGoalButton = pillButton(QStringLiteral("📝 全局目标"), 120, Theme::color(ThemeColor::Purple));
    connect(globalGoalButton, &QPushButton::clicked, this, [this]() {
        onOpenTimeline(QStringLiteral("global-goal"));
    });
    actionRow->addWidget(globalGoalButton);
    auto *addGoalButton = pillButton(QStringLiteral("+ 添加目标"), 130,
                                     Theme::current().accentColor);
    connect(addGoalButton, &QPushButton::clicked, this, &GoalsPage::onAddGoal);
    actionRow->addWidget(addGoalButton);
    // 副标题下方留白与统计页一致（统计页 = 副标题外边距 0,0,0,24；目标页原值 36）
    contentLayout->addSpacing(24);
    contentLayout->addLayout(actionRow);

    buildHeader(contentLayout);

    m_cardsLayout = new QVBoxLayout;
    m_cardsLayout->setContentsMargins(0, 0, 0, 0);
    m_cardsLayout->setSpacing(0);
    // 空态提示（仅搜索无结果时显示）：常驻布局（隐藏时不参与布局），重建只切换可见性
    m_emptyHint = new QLabel(QStringLiteral("没有匹配的目标"));
    m_emptyHint->setObjectName("pageHint");
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setVisible(false);
    m_cardsLayout->addWidget(m_emptyHint);
    m_cardsLayout->addStretch();
    contentLayout->addLayout(m_cardsLayout);
    contentLayout->addStretch();

    // "修改父目标"子菜单惰性构建：卡片右键打开菜单时才遍历目标树
    m_parentMenuBuilder = [this](GoalSelectionMenu &target, const GoalRow &row,
                                 const std::function<void(const QString &)> &onPick) {
        addParentGoalMenuItems(target, row, onPick);
    };

    m_scrollArea->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    layout->addWidget(m_scrollArea, 1);

    // 排序箭头是烘焙位图，页签配色是写在样式表里的字面色：换主题后都要按新主题重算。
    // 页签这条不能省：选中态的底色/未选中字色都是 `updateTabStyles()` 按当前主题现算的，
    // 不能只靠 `Theme::apply` 的字面替换（白字已改成关键字写法，见 `Theme.h` 的
    // `chipLabelStyleSheet`；配色表本身仍要重算一遍）。
    Theme::onThemeChanged(this, [this]() {
        updateSortButtons();
        updateTabStyles();
    });

    // 数据变了只做"要不要刷"的判断：可见就地刷新，不可见只记脏（统一判据见
    // controls/RefreshGate、ADR-0065）。在别处停止计时累加时长、快速记录窗写目标、
    // 外部写入者改 goals.json，都不必"切走再切回"才看到；隐藏时也不再查询/建卡/重排。
    // **只认 goals.json**（ADR-0074）：sessions/settings 的变化与本页无关，不该触发整份
    // 解析 + 全量查询 + 更新卡片；`notifyStale()`（换数据目录）会报全部文件，那条路照旧。
    connect(m_context.watcher, &Watcher::dataChangedPaths, this,
            [this](const QVector<QString> &paths) {
                if (anyPathChanged(paths, {m_context.goalsPath})) {
                    onDataChanged();
                }
            });

    // 卡片构建延迟到首次显示（页面在主窗启动时创建但不可见，数据量大时不白建）
}

GoalsPage::~GoalsPage()
{
    // 内容若一直没挂上（从未显示、预热也没跑到），它没有父级，需要在这里收掉；
    // 挂上之后它归 viewport，由 Qt 的父子关系释放。
    if (!m_contentAttached) {
        delete m_content;
        m_content = nullptr;
    }
}

void GoalsPage::buildHeader(QVBoxLayout *layout)
{
    // 状态选项卡行（108x40、间距 12、左对齐）
    auto *tabRow = new QHBoxLayout;
    tabRow->setSpacing(12);
    tabRow->setContentsMargins(kShadowMargin, 0, kShadowMargin, 0);
    const QStringList tabTexts = {QStringLiteral("进行中"), QStringLiteral("完成"),
                                  QStringLiteral("失败"), QStringLiteral("搁置"),
                                  QStringLiteral("全部")};
    for (int i = 0; i < kTabCount; ++i) {
        auto *button = new HoverScaleButton;
        button->setText(tabTexts.at(i));
        button->setFixedSize(108, 40);
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        // 文字样式与计时页"计时/倒计时"、番茄钟页"专注/休息"那排一致（见 chipLabelFont）：
        // 只能走 QFont，写进样式表会被 QSS 重解析字体时丢掉 hintingPreference
        button->setFont(chipLabelFont(button->font()));
        connect(button, &QPushButton::clicked, this, [this, i]() { onTabClicked(i); });
        tabRow->addWidget(button);
        m_tabButtons[i] = button;
    }
    m_tabButtons[0]->setChecked(true); // 默认"进行中"
    tabRow->addStretch();
    layout->addSpacing(28);
    layout->addLayout(tabRow);

    // 标题 + 排序 + 搜索同行（网格：状态标题 / 两个排序 / * 弹性 / 搜索框）
    auto *toolRow = new QHBoxLayout;
    toolRow->setSpacing(0);
    toolRow->setContentsMargins(kShadowMargin, 0, kShadowMargin, 0);

    m_statusTitle = new QLabel(QStringLiteral("进行中"));
    QFont statusFont = m_statusTitle->font();
    statusFont.setPixelSize(20);
    statusFont.setWeight(QFont::DemiBold);
    m_statusTitle->setFont(statusFont);
    m_statusTitle->setStyleSheet(QStringLiteral("color: %1;")
                                     .arg(Theme::current().textPrimary.name()));
    toolRow->addWidget(m_statusTitle);

    // 排序按钮 40x32（V 形箭头图标，路径箭头，悬停放大 1.05）
    const auto sortButton = [](const QString &tooltip) {
        auto *button = new HoverScaleButton;
        button->setFixedSize(40, 32);
        button->setIconSize(QSize(16, 16));
        button->setCursor(Qt::PointingHandCursor);
        button->setToolTip(tooltip);
        return button;
    };
    m_sortUpdatedButton = sortButton(QStringLiteral("更新时间排序"));
    toolRow->addSpacing(14);
    toolRow->addWidget(m_sortUpdatedButton);
    m_sortCreatedButton = sortButton(QStringLiteral("创建时间排序"));
    toolRow->addSpacing(8);
    toolRow->addWidget(m_sortCreatedButton);

    toolRow->addStretch(1);

    // 搜索框卡片（卡片样式阴影+描边、高 40、最小宽 240；
    // 聚焦时描边换强调色 1.5px，由 eventFilter 切换）
    m_searchCard = new HoverCardFrame;
    m_searchCard->setShadowBorderStyle(ThemeColor::CardBackground, ThemeColor::BorderColor,
                                       1.0, 12, kShadowMargin);
    m_searchCard->setFixedSize(240 + 2 * kShadowMargin, 40 + 2 * kShadowMargin);
    auto *searchLayout = new QHBoxLayout(m_searchCard);
    searchLayout->setContentsMargins(kShadowMargin, kShadowMargin, kShadowMargin, kShadowMargin);
    searchLayout->setSpacing(0);

    auto *searchIcon = new QLabel(QStringLiteral("🔍"));
    searchIcon->setFixedSize(40, 40);
    searchIcon->setAlignment(Qt::AlignCenter);
    searchIcon->setStyleSheet(QStringLiteral("color: %1; font-size: 14px; background: transparent;")
                                  .arg(Theme::current().textTertiary.name()));
    searchLayout->addWidget(searchIcon);

    m_searchEdit = new QLineEdit;
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索目标标题或描述..."));
    // 这里**不要**写 color：QSS 一旦给了 color，Qt 就把该控件的 PlaceholderText 角色
    // 改写成"这个颜色 + 50% 透明度"（实测为 #111827@50%），占位文字因此比 
    // TextTertiary #6B7280 淡约 20%，而且改调色板也覆盖不了它。正文色交给应用级调色板
    // （QPalette::Text = textPrimary），占位文字再按 TextTertiary 显式指定。
    m_searchEdit->setStyleSheet(QStringLiteral(
        "QLineEdit { background: transparent; border: none; font-size: 14px; }"));
    m_searchEdit->installEventFilter(this);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_search = text.trimmed();
        // 清除按钮跟随搜索词（可见性切换）
        m_clearSearchButton->setVisible(!m_search.isEmpty());
        // 连打只重启这一只 200ms 单次表（与时间线搜索去抖同一个 200ms）：
        // trim 后与上次已应用词相同则连表都不挂，不会再整份解析一遍（ADR-0066）。
        m_searchDebounce.setText(m_search);
    });
    searchLayout->addWidget(m_searchEdit, 1);

    m_clearSearchButton = new HoverScaleButton;
    m_clearSearchButton->setText(QStringLiteral("✕"));
    m_clearSearchButton->setFixedSize(40, 40);
    m_clearSearchButton->setCursor(Qt::PointingHandCursor);
    m_clearSearchButton->setVisible(false); // 无搜索词时隐藏
    m_clearSearchButton->setStyleSheet(QStringLiteral(
        "QPushButton { background: transparent; border: none; color: %1; font-size: 13px; }")
                                           .arg(Theme::current().textTertiary.name()));
    connect(m_clearSearchButton, &QPushButton::clicked, m_searchEdit, &QLineEdit::clear);
    searchLayout->addWidget(m_clearSearchButton);

    toolRow->addWidget(m_searchCard);
    layout->addSpacing(28);
    layout->addLayout(toolRow);
    layout->addSpacing(24);

    connect(m_sortUpdatedButton, &QPushButton::clicked, this, [this]() {
        // 各排序键独立记忆方向（更新时间排序方向 / 创建时间排序方向）
        if (m_sortBy == 0) {
            m_updatedAtOrder = m_updatedAtOrder == 1 ? 0 : 1;
        } else {
            m_sortBy = 0;
        }
        updateSortButtons();
        refresh();
    });
    connect(m_sortCreatedButton, &QPushButton::clicked, this, [this]() {
        if (m_sortBy == 1) {
            m_createdAtOrder = m_createdAtOrder == 1 ? 0 : 1;
        } else {
            m_sortBy = 1;
        }
        updateSortButtons();
        refresh();
    });
    updateSortButtons();
    updateTabStyles();
    updateStatusTitle();
}

void GoalsPage::showEvent(QShowEvent *event)
{
    // 首次打开 / 空闲预热没跑到时，这里把内容挂上；预热已经付过 emoji 的话这一下很便宜。
    ensureContentAttached();
    QWidget::showEvent(event);
    // 首次显示、或隐藏期间数据变过：补一次；一直干净就不重复重建。
    // goals.json 会被别处改写（计时页/番茄钟页停止计时时累加目标时长、新建子目标），
    // 那份变化由 watcher 在隐藏期间记脏，这里只消费"脏"这一件事。重建会重置滚动
    // 位置，这里自己存回去——找滚动区与恢复都走 RowHost 的共用口径
    // （controls/RowHost.h），不再手写"向上找 QScrollArea"那三行。
    if (m_probes != nullptr) {
        m_probes->noteShowRefresh(0);
    }
    if (!m_refreshGate.shouldRefreshOnShow()) {
        return;
    }
    const int scroll = RowHost::scrollValueOf(m_scrollArea);
    QElapsedTimer timer;
    timer.start();
    refresh();
    if (m_probes != nullptr) {
        m_probes->noteShowRefresh(timer.nsecsElapsed() / 1000);
    }
    RowHost::setScrollValueOf(m_scrollArea, scroll);
}

bool GoalsPage::eventFilter(QObject *watched, QEvent *event)
{
    // 搜索框聚焦描边（获得/失去焦点：AccentColor 1.5px / BorderColor 1px）。
    // 探针的重绘计数不在这里：那是 `probes/GoalsProbes` 自己装的事件过滤器（ADR-0038）。
    if (watched == m_searchEdit && m_searchCard != nullptr) {
        if (event->type() == QEvent::FocusIn) {
            m_searchCard->setBorder(ThemeColor::AccentColor, 1.5);
        } else if (event->type() == QEvent::FocusOut) {
            m_searchCard->setBorder(ThemeColor::BorderColor, 1.0);
        }
    }
    return QWidget::eventFilter(watched, event);
}

int GoalsPage::currentOrder() const
{
    return m_sortBy == 0 ? m_updatedAtOrder : m_createdAtOrder;
}

void GoalsPage::updateSortButtons()
{
    // 选中态：激活键蓝底白箭头，另一键灰底灰箭头
    const QColor accent = Theme::current().accentColor;
    const QColor hover = Theme::current().hoverColor;
    const QColor secondary = Theme::current().textSecondary;
    const auto apply = [&](QPushButton *button, bool active, int order) {
        // ▲=降序（路径 M6,12L12,6L18,12），▼=升序（M6,6L12,12L18,6）
        button->setIcon(sortChevronIcon(order == 1,
                                        active ? QColor(Qt::white) : secondary,
                                        button->devicePixelRatioF()));
        button->setStyleSheet(
            QStringLiteral("QPushButton { background-color: %1; border: none;"
                           " border-radius: 8px; }")
                .arg(active ? accent.name() : hover.name()));
    };
    apply(m_sortUpdatedButton, m_sortBy == 0, m_updatedAtOrder);
    apply(m_sortCreatedButton, m_sortBy == 1, m_createdAtOrder);
}

void GoalsPage::onTabClicked(int tabIndex)
{
    m_tab = tabIndex == 4 ? -1 : tabIndex;
    for (int i = 0; i < kTabCount; ++i) {
        m_tabButtons[i]->setChecked(i == tabIndex);
    }
    updateTabStyles();
    updateStatusTitle();
    refresh();
}

void GoalsPage::updateTabStyles()
{
    // 激活 tab 蓝底白字，其余灰底灰字
    const QColor accent = Theme::current().accentColor;
    const QColor hover = Theme::current().hoverColor;
    const QColor secondary = Theme::current().textSecondary;
    for (int i = 0; i < kTabCount; ++i) {
        const bool active = m_tabButtons[i]->isChecked();
        // 小标签那一档（见 Theme.h 的 chipLabelStyleSheet）：早期实现这排 tab 跟的是
        // 默认字号 12 + 常规字重，实机看着比周围一圈字都"细弱"。激活蓝底白字、其余灰底灰字
        // 刷新状态按钮配色。
        m_tabButtons[i]->setStyleSheet(
            chipLabelStyleSheet(active ? accent : hover, active ? QColor(Qt::white) : secondary,
                                10));
    }
}

void GoalsPage::updateStatusTitle()
{
    // 当前 tab 标题（带"已"前缀，与 tab 按钮文案不同）
    static const QStringList titles = {QStringLiteral("进行中"), QStringLiteral("已完成"),
                                       QStringLiteral("已失败"), QStringLiteral("已搁置")};
    m_statusTitle->setText(m_tab == -1 ? QStringLiteral("全部目标") : titles.at(m_tab));
}

void GoalsPage::onDataChanged()
{
    // 候选 06：先认掉**本页自己写出的那一代**。写动作后的显式 refresh() 已经按新
    // `goalsStamp` 取数并画完；`GoalRepository::edit()` 刻意不 rebase（ADR-0151），
    // 约 100ms 后 Watcher 仍会把这次自写报回来。同一代再整份 aliveIds + queryRows +
    // 卡片池维护纯属重复工作，而且用户会看到第二次重排。
    //
    // 只跳过“已渲染过且指纹非空”的这一种：空指纹表示监视器还没建/文件不可读，
    // 此时无从判断，宁可照旧刷新。外部写入、换数据目录、别的写者都会先推进
    // `m_context.goalsStamp`，两者不同 → 继续走下面的闸门。
    if (!m_renderedGoalsStamp.isEmpty() && m_context.goalsStamp == m_renderedGoalsStamp) {
        if (m_probes != nullptr) {
            m_probes->noteWatcherEchoSkip();
        }
        return;
    }
    // 不可见时只记脏：不查询、不建卡、不重排；showEvent 再消费一次
    //（与 TimelineWindow 的 m_reloadPending、ReportWindow 的 isVisible() 同一口径）。
    if (m_refreshGate.onDataChanged(isVisible())) {
        refresh();
    }
}

qint64 GoalsPage::prewarm()
{
    if (m_probes != nullptr) {
        m_probes->notePrewarm(0);
    }
    // 挂内容本身也要付（第一次 emoji 字体回退）；预热队列在它之前已经画过一次 emoji，
    // 所以这里只做挂载与（脏时才做的）取数/建池。
    ensureContentAttached();
    if (!m_refreshGate.isDirty()) {
        return 0; // 已经建过（或用户先点开了这一页）：不重复查/建
    }
    QElapsedTimer timer;
    timer.start();
    refresh();
    const qint64 micros = timer.nsecsElapsed() / 1000;
    if (m_probes != nullptr) {
        m_probes->notePrewarm(micros);
    }
    return micros;
}

void GoalsPage::ensureContentAttached()
{
    if (m_contentAttached || m_scrollArea == nullptr || m_content == nullptr) {
        return;
    }
    m_contentAttached = true;
    m_scrollArea->setWidget(m_content);
}

void GoalsPage::refresh()
{
    // 兜底：任何刷新都要先有内容列；正常路径由 showEvent / prewarm 先挂好。
    ensureContentAttached();
    // 任何显式刷新都先消费当前搜索词、停掉挂起的搜索表：否则 tab/排序/数据变化/
    // 写入后刚刷完，200ms 到点又用同一个词刷第二遍（与 `TimelineWindow::rebuildList`
    // 开头停 `m_searchTimer` 同一条；ADR-0066）。
    m_searchDebounce.cancelPending(m_search);
    QElapsedTimer timer;
    timer.start();
    const bool rendered = rebuildCards();
    if (m_probes != nullptr) {
        m_probes->noteRefresh(timer.nsecsElapsed() / 1000, rendered);
    }
    if (rendered) {
        // 这一轮取数用的就是此刻的 `goalsStamp`（`rebuildCards()` 内部的 `snapshot()`
        // 走带指纹的读）。记住它，Watcher 稍后报回同一代时 `onDataChanged()` 即可跳过。
        // 失败/取消的写动作没有写出新字节，`goalsStamp` 不会前进，因此这里记下的仍是
        // 与当前画面一致的那一代——不会把“没写成功”误记成“已经渲染了新内容”。
        m_renderedGoalsStamp = m_context.goalsStamp;
        m_refreshGate.markClean();
    } else {
        m_refreshGate.markDirty(); // 快照无效：保留旧卡片，下次显示/变化再试
    }
}

bool GoalsPage::rebuildCards()
{
    // 一次加载的读快照：查询行（字段齐备，含展示名与"隶属于"标题）+ 存活 id（池剪枝）
    GoalRepository::Snapshot snapshot = m_context.goals->snapshot();
    if (!snapshot.isValid()) {
        return false;
    }
    const QSet<QString> aliveIds = snapshot.aliveIds();
    const QVector<GoalRow> rows = snapshot.queryRows(m_tab, m_search, m_sortBy, currentOrder());

    // 搜索时命中子目标的行必须自动显示（搜索命中链自动展开）：
    // 查询结果本身就是过滤后的匹配链，全部面板展开即可。
    const bool searchActive = !m_search.isEmpty();

    // 重建期间整体停绘，避免"旧条目先消失再出现"的闪烁。
    QWidget *listHost = m_cardsLayout->parentWidget();
    if (listHost != nullptr) {
        listHost->setUpdatesEnabled(false);
    }

    // 池先按存活 id 剪枝（父卡退役会带走子卡的池键），再把这一轮查询树交给它：
    // DFS 父链校验 / 子索引 / 展开路径都在 `GoalQueryTree` 与 `GoalCardPool` 里，
    // 页面不再自己维护身份、挂载、父子、展开四本账。
    m_cardPool.prune(aliveIds);
    m_cardPool.setRows(rows, searchActive);

    // 重绘计数只服务 --debug-goals-tab（与时间线那边的口径一致，便于对着量）：
    // 探针开着计数开关时，给池里这一轮的卡补挂（ADR-0038 的挂载点）。
    if (m_probes != nullptr) {
        m_probes->noteCardsRebuilt();
    }

    // 空态提示只在"搜索无结果"时出现：页面本来就没有目标（首次使用、当前 tab 无
    // 匹配状态）时页面就是空的，此时提示"没有匹配的目标"会误导用户去找搜索框。
    // 对应报表窗 ReportWindow 的同名提示（有目标但过滤后为空才显示）。
    m_emptyHint->setVisible(searchActive && rows.isEmpty());

    if (listHost != nullptr) {
        listHost->setUpdatesEnabled(true);
    }
    return true;
}

GoalCard *GoalsPage::createCardForPool(const GoalRow &row, const QString &parentTitle)
{
    auto *card = new GoalCard(row, parentTitle);
    card->setParentMenuBuilder(m_parentMenuBuilder);
    connect(card, &GoalCard::statusActionRequested, this, &GoalsPage::onChangeStatus);
    connect(card, &GoalCard::recurringOnceRequested, this, &GoalsPage::onRecurringOnce);
    connect(card, &GoalCard::openDetailRequested, this, &GoalsPage::onOpenDetail);
    connect(card, &GoalCard::addSubgoalRequested, this, &GoalsPage::onAddSubgoal);
    connect(card, &GoalCard::timelineRequested, this, &GoalsPage::onOpenTimeline);
    connect(card, &GoalCard::boardRequested, this, &GoalsPage::onOpenBoard);
    connect(card, &GoalCard::removeRequested, this, &GoalsPage::onRemove);
    connect(card, &GoalCard::setTopLevelRequested, this, &GoalsPage::onSetTopLevel);
    connect(card, &GoalCard::setParentRequested, this, &GoalsPage::onSetParent);
    connect(card, &GoalCard::expandToggled, this, &GoalsPage::onExpandToggled);
    // 探针开着时，按需新建的卡也装重绘计数（与 rebuildCards 结尾同一口径）。
    if (m_probes != nullptr) {
        m_probes->noteCardCreated(card);
    }
    return card;
}

void GoalsPage::mountTopLevelCard(GoalCard *card)
{
    // 顶层卡片插到尾部 stretch 之前，从页面顶部排列。
    // 必须先 removeWidget：复用池里的卡片已经在布局中，直接 insertWidget
    // 只会把它"移动"到 count()-1；而 count()-1 此时指向的是布局里的
    // 倒数第二个控件而不是 stretch（前一轮挂载已经把卡片排到了 stretch
    // 之后），结果顶层卡片被移到 stretch 后面——多余空间被 stretch 吃掉，
    // 卡片整体下沉、多次切换 tab 后布局顺序还会错乱。
    m_cardsLayout->removeWidget(card);
    m_cardsLayout->insertWidget(m_cardsLayout->count() - 1, card);
}

void GoalsPage::addParentGoalMenuItems(
    GoalSelectionMenu &target, const GoalRow &forRow,
    const std::function<void(const QString &)> &onPick) const
{
    // 递归结构：列出根目标，有子目标的项挂同构
    // 次级菜单（悬停展开、点父项选父目标——GoalSelectionMenu 行为），叶子点击
    // 直接选择。不过滤状态（候选含已完成/失败/搁置目标）。
    //
    // **排除集合实际是**：全局目标、forRow 自身（连它整棵子树）、forRow 的**当前父目标**
    // （也连它整棵子树）——最后这一条**顺带把兄弟也排除了**，因为兄弟就在当前父目标的子树里。
    // 这是**接受的现状**，不是缺陷：想挂到兄弟下面就先"置为顶层"、再挂到那一层（两步）。
    // 两种排除用的是同一个 `skipDepth` 机制，所以"排除一个节点"必然连它的子树一起排除；
    // 真要让兄弟可选，得把两种排除拆开（自身→连子树；当前父目标→只跳它自己这一个节点）。
    const QVector<GoalRow> rows = m_context.goals->snapshot().flattenRows();
    const QString globalId = QStringLiteral("global-goal");

    int skipDepth = -1; // 被排除节点及其子树的最深层级
    QVector<QMenu *> menuByDepth{&target};
    for (const GoalRow &row : rows) {
        const int depth = row.depth;
        if (skipDepth >= 0) {
            if (depth > skipDepth) {
                continue; // 被排除节点的后代整棵跳过
            }
            skipDepth = -1; // 回到排除节点同级或更浅
        }
        const QString id = row.id;
        if (id.isEmpty() || id == globalId || id == forRow.id || id == forRow.parentId) {
            skipDepth = depth;
            continue;
        }
        if (depth < 0 || depth >= menuByDepth.size()) {
            continue; // 防御：父链缺失时无法挂载
        }
        const QString displayName = row.displayTitle;
        QMenu *parentMenu = menuByDepth.at(depth);
        if (row.hasChildren) {
            // 有子目标：挂同构次级菜单（点该项本身选它，悬停展开子目标）
            auto *sub = new GoalSelectionMenu(parentMenu);
            sub->setTitle(displayName);
            parentMenu->addMenu(sub)->setData(id);
            menuByDepth.resize(depth + 2);
            menuByDepth[depth + 1] = sub;
        } else {
            QAction *action = parentMenu->addAction(displayName);
            action->setData(id);
            // onPick 必须按值捕获：它是调用方传进来的临时 std::function（GoalCard 在
            // open菜单里现构造一个 lambda），菜单 exec() 时该临时对象早已析构，
            // 按引用捕获（[&onPick]）会调用已销毁对象——表现为点了没反应或崩溃。
            connect(action, &QAction::triggered, &target,
                    [onPick, id]() { onPick(id); });
        }
    }
}

/// 写流程的副作用装配：生产实现只在这里接一次。页面其余代码只发请求，不再自己
/// “写完顺手做几件事”——那正是八个槽各抄一遍的来处（`pages/GoalMutationFlow.h`）。
GoalMutationFlow GoalsPage::mutationFlow()
{
    GoalMutationPorts ports;
    ports.write = [this](const GoalMutationRequest &request) {
        return RepositoryGoalWriter(m_context.goals).write(request);
    };
    ports.invalidateGoalTitles = [this]() { m_sessions.invalidateGoalTitles(); };
    ports.switchGoal = [this](const QString &fromGoalId, const QString &toGoalId) {
        // 父目标正是计时器/番茄钟的当前目标时，把当前目标一并切到新子目标。
        // 计时器（秒表）走"切目标但保留运行/暂停状态、旧目标先结算"的入口（ADR-0167）；
        // 番茄钟仍沿用"只换目标、不动计时"的 setGoalId（ADR-0166 第 3 节）。
        m_sessions.forEach([&](SessionController &controller) {
            if (controller.goalId() != fromGoalId) {
                return;
            }
            if (controller.kind() == TimerKind::Timer) {
                controller.switchGoalPreservingTimerState(toGoalId);
            } else {
                controller.setGoalId(toGoalId);
            }
        });
    };
    ports.purgeGoalReferences = [this](const QStringList &removedIds) {
        // 清除计时器/番茄钟对被删目标的引用（当前目标置空；
        // 控制器回到全局目标哨兵，视图下一次刷新跟上）。
        m_sessions.forEach([&removedIds](SessionController &controller) {
            controller.purgeGoalReferences(removedIds);
        });
    };
    ports.playStatusSound = [](GoalStatusAction action) {
        AudioService::instance().playGoalStatusSound(action);
    };
    ports.closeBoard = [this](const QString &goalId) {
        // 不用 close()：带 WA_DeleteOnClose 的板窗会稍后析构，析构里的保存
        // 会把下面刚删掉的 boards/<id>.json 又写回来。
        if (QWidget *window = m_boardWindows.take(goalId).data()) {
            if (auto *board = qobject_cast<BoardWindow *>(window)) {
                board->discardWithoutSaving();
            } else {
                window->close();
            }
        }
    };
    ports.removeBoardFile = [this](const QString &goalId) {
        BoardStore(m_context.dataPath).remove(goalId);
    };
    ports.closeDetail = [this](const QString &goalId) {
        // 目标被删：已开的详情窗没有可编辑的对象了，直接关掉（ADR-0164）。
        // 这里 take() 掉表项，finished 的回调不会再去动同一格。
        if (GoalDetailDialog *dialog = m_detailWindows.take(goalId).data()) {
            dialog->close();
        }
    };
    ports.expand = [this](const QString &goalId) { m_cardPool.expand(goalId); };
    ports.collapse = [this](const QString &goalId) { m_cardPool.collapse(goalId); };
    ports.refresh = [this]() { refresh(); };
    ports.reportFailure = [this](const QString &title, const QString &detail) {
        MessageBoxWindow::information(this, title, detail);
    };
    return GoalMutationFlow(std::move(ports));
}

void GoalsPage::onAddGoal()
{
    AddGoalDialog dialog(QStringLiteral("添加目标"), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    mutationFlow().addRootGoal(dialog.goalTitle(), dialog.description(), dialog.goalType());
}

void GoalsPage::onChangeStatus(const QString &goalId, GoalStatusAction action)
{
    mutationFlow().changeStatus(goalId, action);
}

void GoalsPage::onRecurringOnce(const QString &goalId)
{
    mutationFlow().recurringOnce(goalId);
}

void GoalsPage::onOpenDetail(const QString &goalId)
{
    // 一次窄查询取齐详情窗要显示的全部事实（四个文本字段 + 类型/时间/时长）。
    // 字段编号 0..3 与“整份扁平行里找那一条”都收在 `Snapshot::details()` 里。
    const std::optional<GoalDetails> details = m_context.goals->snapshot().details(goalId);
    if (!details) {
        // 目标已经不在了：关掉还开着的那一扇，不留一个只能报错的编辑器。
        if (GoalDetailDialog *stale = m_detailWindows.take(goalId).data()) {
            stale->close();
        }
        return;
    }

    // 同一个目标只留一扇详情窗（ADR-0164）：再点只抬起来。已经 close、但还在等
    // deleteLater 的旧窗不复用——那会"抬一下又消失"（与板窗同一条判断）。
    if (GoalDetailDialog *existing = m_detailWindows.value(goalId).data()) {
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        if (existing->isVisible()) {
            existing->show();
            existing->raise();
            existing->activateWindow();
            return;
        }
        m_detailWindows.remove(goalId);
    }

    auto *dialog = new GoalDetailDialog(m_context, *details, this);
    // 非模态：详情开着时主窗口/其它窗口仍可操作。
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // 保存结果现在回到对话框：只有写成功才关闭；失败保留草稿（ADR-0164）。
    dialog->setSaveHandler([this](const GoalDetailSaveRequest &request) {
        const GoalMutationOutcome outcome =
            mutationFlow().saveDetails(request.goalId, request.values.title,
                                       request.values.description, request.values.processAnalysis,
                                       request.values.resultFeedback, request.values.goalType,
                                       request.changedMask);
        return outcome.written();
    });
    connect(dialog, &GoalDetailDialog::boardRequested, this, &GoalsPage::onOpenBoard);
    m_detailWindows.insert(goalId, dialog);
    // 关窗（取消 / 保存成功 / 删除目标）后把表项删掉；正常路径下 QPointer 也会置空，
    // 但留下一个空表项会让"打开同一目标"多一次无谓的分支。
    connect(dialog, &QDialog::finished, this, [this, goalId, dialog](int) {
        if (m_detailWindows.value(goalId).data() == dialog) {
            m_detailWindows.remove(goalId);
        }
    });
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void GoalsPage::onOpenTimeline(const QString &goalId)
{
    // **同一个目标只留一个时间线窗**（P1-6）：窗口各带三份会话内备忘（图片尺寸/视频事实/
    // 抽帧），开两份就是同一批附件读两遍、内存也留两份。再点一次只把已开的那一个抬起来；
    // `QPointer` 在关窗时自动置空，所以这里不需要反注册。
    if (QWidget *existing = m_timelineWindows.value(goalId).data()) {
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }
    // 目标标题（全局目标按钮/卡片右键菜单入口）
    const QString title = m_context.goals->title(goalId);
    auto *window = new TimelineWindow(m_context, goalId, title.isEmpty()
                                                            ? QStringLiteral("时间线")
                                                            : title);
    window->setAttribute(Qt::WA_DeleteOnClose);
    m_timelineWindows.insert(goalId, window);
    window->show();
    window->raise();
}

void GoalsPage::onOpenBoard(const QString &goalId)
{
    // 同一个目标只留一块板窗（与时间线窗同一条规矩）：再点只抬起来。
    //
    // **“QPointer 还在”不等于“窗还开着”**：`WA_DeleteOnClose` 的板窗在 close() 之后、
    // deleteLater 真正执行之前还会在注册表里留一小段。用户关板后立刻再点「分析板」时，
    // 旧窗已经 hidden；若这里直接 show() 它，它会先露一下又被 deleteLater 删掉——表现
    // 就是“再打开打不开”。只有仍可见 / 最小化的旧窗才复用，已经关掉的一律建新窗。
    if (QWidget *existing = m_boardWindows.value(goalId).data()) {
        if (existing->isMinimized()) {
            existing->showNormal();
        }
        if (existing->isVisible() || existing->isMinimized()) {
            existing->show();
            existing->raise();
            existing->activateWindow();
            return;
        }
        m_boardWindows.remove(goalId);
    }
    const QString title = m_context.goals->title(goalId);
    // **不传父窗**：板窗与图片查看窗同一条生命周期——打开它的页面重建/关闭都不该把它
    // 带走；只由用户关这扇窗或应用退出来结束。
    auto *window = new BoardWindow(m_context, goalId, title);
    window->setAttribute(Qt::WA_DeleteOnClose);
    // 板上的语音/时间线条目双击“打开来源”：走与目标右键“时间线”同一个入口
    // （同一目标已有时间线窗时只抬起来，不新开第二个）。
    connect(window, &BoardWindow::timelineRequested, this, &GoalsPage::onOpenTimeline);
    connect(window, &BoardWindow::goalDetailRequested, this, &GoalsPage::onOpenDetail);
    m_boardWindows.insert(goalId, window);
    window->show();
    window->raise();
    window->activateWindow();
}

void GoalsPage::onAddSubgoal(const QString &parentGoalId)
{
    AddGoalDialog dialog(QStringLiteral("添加子目标"), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    addSubgoal(parentGoalId, dialog.goalTitle(), dialog.description(), dialog.goalType());
}

QString GoalsPage::addSubgoal(const QString &parentGoalId, const QString &title,
                              const QString &description, int type)
{
    // 展开父卡、切计时器目标（父目标正是当前目标时）、刷新，都在写流程的后果表里；
    // 这里只把新目标 id 交回给调用方。
    const GoalMutationOutcome outcome =
        mutationFlow().addSubgoal(parentGoalId, title, description, type);
    return outcome.written() ? outcome.id : QString();
}

void GoalsPage::onRemove(const QString &goalId)
{
    if (!ConfirmDialog::askDestructive(this, QStringLiteral("删除确认"),
                                       QStringLiteral("确定要删除该目标吗？其子目标与相关计时记录将一并删除。"),
                                       QStringLiteral("删除"))) {
        return;
    }
    // 清计时器引用、关板窗并删板文件、收起被删卡、刷新：全部按被删子树 id 在流程里做。
    mutationFlow().removeSubtree(goalId);
}

void GoalsPage::onSetTopLevel(const QString &goalId)
{
    // 从父级移除后加入根列表（空父 = 置顶）
    mutationFlow().setTopLevel(goalId);
}

void GoalsPage::onSetParent(const QString &goalId, const QString &newParentId)
{
    // 先脱离原父，再挂到新父；挂靠后展开新父目标让用户看到结果。
    mutationFlow().setParent(goalId, newParentId);
}

void GoalsPage::onExpandToggled(const QString &goalId, bool expanded)
{
    // 展开/收起已在卡片内部完成（子面板可见性切换），列表不重建
    // （按钮点击只切换子目标面板可见性）。
    // 补建子卡 / 退役子树 / 搜索态例外都在池里（`GoalCardPool::expand/collapse`）。
    if (expanded) {
        m_cardPool.expand(goalId);
        return;
    }
    m_cardPool.collapse(goalId);
}

} // namespace jiwei
