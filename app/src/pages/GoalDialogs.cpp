#include "pages/goals_dialogs.h"

#include "appcontext.h"
#include "controls/ConfirmDialog.h" // 提示框：空标题提示
#include "controls/HoverEffects.h"  // ThinScrollBar
#include "controls/ScrollSurface.h"
#include "data/DataChange.h"        // Watcher / anyPathChanged
#include "durationtext.h"           // formatDurationLong
#include "pages/GoalFormWidgets.h"  // 输入卡 / 标签 / 按钮 / 多行输入框（两扇窗共用）
#include "theme/Theme.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QTimer>
#include <QPalette>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QStringList>
#include <QTextCursor>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QVector>

#include <utility>

namespace jiwei
{

AddGoalDialog::AddGoalDialog(const QString &windowTitle, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(windowTitle);
    // 先强制创建原生窗口再登记主题窗口：标题栏暗色（DWM）必须在第一次上屏前设好，
    // 否则暗色主题下会先出现一帧浅色标题栏（"闪白"的后半段）。与详情窗同一处理。
    setAttribute(Qt::WA_NativeWindow, true);
    Theme::registerThemeWindow(this);
    setWindowRoundedCorners(this, true);
    QPalette dialogPalette = palette();
    dialogPalette.setColor(QPalette::Window, Theme::color(ThemeColor::Background));
    setPalette(dialogPalette);
    setAutoFillBackground(true);
    resize(kAddGoalWidth, kAddGoalHeight);
    // 居中于父窗口：居中到父窗口（无父则居中屏幕）
    if (parent != nullptr) {
        move(parent->window()->frameGeometry().center() - QPoint(width() / 2, height() / 2));
    }
    setStyleSheet(QStringLiteral("QDialog { background-color: %1; }")
                      .arg(Theme::color(ThemeColor::Background).name()));

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(kDialogMargin, kDialogMargin, kDialogMargin, kDialogMargin);
    rootLayout->setSpacing(0);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_scroll));
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    Theme::setTransparentBackground(m_scroll);
    rootLayout->addWidget(m_scroll);

    // 内容列用 ScrollSurface（整块不透明页面底 + WA_OpaquePaintEvent），
    // 让 QScrollArea 走缓存位块搬移而不是每步重画整页（见 ScrollSurface 的说明）。
    auto *content = new ScrollSurface;
    content->setObjectName(QStringLiteral("addGoalScrollContent"));
    content->setMaximumWidth(contentColumnWidth());
    auto *contentLayout = new QVBoxLayout(content);
    // 右边距布局外边距=0,0,16,0（给细滚动条留出滚动槽）
    contentLayout->setContentsMargins(0, 0, kScrollContentRightMargin, 0);
    contentLayout->setSpacing(0);

    // ---- 标题行：圆点 + "目标标题" + 类型标签组（外边距 0,0,0,8）----
    auto *titleRow = new QWidget(content);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(0);
    auto *dot = new QWidget(titleRow);
    dot->setFixedSize(5, 5);
    dot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 2px;")
                           .arg(Theme::color(ThemeColor::AccentColor).name()));
    titleLayout->addWidget(dot, 0, Qt::AlignVCenter);
    titleLayout->addSpacing(8);
    auto *titleLabel = new QLabel(QStringLiteral("目标标题"), titleRow);
    QFont titleFont = titleLabel->font();
    titleFont.setPixelSize(15);
    titleFont.setWeight(QFont::DemiBold);
    titleLabel->setFont(titleFont);
    titleLabel->setStyleSheet(QStringLiteral("color: %1;")
                                  .arg(Theme::color(ThemeColor::TextPrimary).name()));
    titleLayout->addWidget(titleLabel, 0, Qt::AlignVCenter);
    titleLayout->addSpacing(24); // 目标类型选择外边距="24,0,0,0"
    m_typeSelector = new GoalTypeSelector(titleRow);
    m_typeSelector->setType(1); // 默认短期（目标类型初值初值）
    titleLayout->addWidget(m_typeSelector, 0, Qt::AlignVCenter);
    titleLayout->addStretch(1);
    m_titleRow = titleRow;
    contentLayout->addWidget(titleRow);
    contentLayout->addSpacing(8);

    // ---- 标题输入卡（输入框最小高=48 / 内边距 12,14,12,14 / 15px）----
    m_titleEdit = createTitleEdit(QString(), content);
    m_titleCard = createInputCard(content);
    wrapInInputCard(m_titleCard, m_titleEdit, kAddGoalTitleEditPadding);
    contentLayout->addWidget(m_titleCard);

    // ---- 描述小标题行（外边距 0,20,0,10）+ 描述输入卡 ----
    m_descriptionHeader = createSectionHeader(QStringLiteral("目标描述"), content);
    contentLayout->addSpacing(kAddGoalSectionGap);
    contentLayout->addWidget(m_descriptionHeader);
    contentLayout->addSpacing(kAddGoalHeaderGap);

    m_descriptionEdit = createMultilineEdit(QString(), content);
    m_descriptionCard = createInputCard(content);
    wrapInInputCard(m_descriptionCard, m_descriptionEdit, kMultilineEditPadding);
    contentLayout->addWidget(m_descriptionCard);

    // ---- 按钮行（外边距 0,30,0,0、右对齐、间距 14）----
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setContentsMargins(0, kAddGoalButtonRowGap, 0, 0);
    buttonRow->setSpacing(kDialogButtonSpacing);
    buttonRow->addStretch(1);
    m_cancel = new DialogButton(QStringLiteral("取消"), content);
    applyPillButtonStyle(m_cancel, Theme::color(ThemeColor::HoverColor),
                         Theme::color(ThemeColor::TextSecondary));
    m_add = new DialogButton(QStringLiteral("添加"), content);
    applyPillButtonStyle(m_add, Theme::color(ThemeColor::AccentColor), QColor(Qt::white));
    m_add->setDefault(true);
    buttonRow->addWidget(m_cancel);
    buttonRow->addWidget(m_add);
    contentLayout->addLayout(buttonRow);
    // 末尾伸缩项：内容列被拉满视口时由它吸收多余高度，而不是把输入卡撑高
    // （布局不拉伸子元素的行为）。
    contentLayout->addStretch(1);

    m_scroll->setWidget(content);

    connect(m_cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_add, &QPushButton::clicked, this, &AddGoalDialog::confirmAdd);
    // 输入框是单行框，Enter 不会换行；这里显式接上"Enter 提交"，
    // 让只用键盘的路径与点"添加"等价。
    connect(m_titleEdit, &QLineEdit::returnPressed, this, &AddGoalDialog::confirmAdd);
}

QString AddGoalDialog::goalTitle() const
{
    return m_titleEdit->text().trimmed();
}

QString AddGoalDialog::description() const
{
    return m_descriptionEdit->toPlainText().trimmed();
}

int AddGoalDialog::goalType() const
{
    return m_typeSelector->goalType();
}

QTextEdit *AddGoalDialog::descriptionEdit() const
{
    return m_descriptionEdit;
}

void AddGoalDialog::dumpGeometry(const QString &path) const
{
    QStringList lines;
    lines << QStringLiteral("dialog %1x%2").arg(width()).arg(height());
    auto add = [&lines](const QString &name, const QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        const QRect rect(widget->mapTo(widget->window(), QPoint(0, 0)), widget->size());
        lines << QStringLiteral("%1 x=%2 y=%3 w=%4 h=%5")
                     .arg(name)
                     .arg(rect.x())
                     .arg(rect.y())
                     .arg(rect.width())
                     .arg(rect.height());
    };
    add(QStringLiteral("scroll"), m_scroll);
    add(QStringLiteral("scrollViewport"), m_scroll->viewport());
    add(QStringLiteral("scrollContent"), m_scroll->widget());
    add(QStringLiteral("titleRow"), m_titleRow);
    add(QStringLiteral("typeSelector"), m_typeSelector);
    add(QStringLiteral("titleCard"), m_titleCard);
    add(QStringLiteral("titleEdit"), m_titleEdit);
    add(QStringLiteral("descriptionHeader"), m_descriptionHeader);
    add(QStringLiteral("descriptionCard"), m_descriptionCard);
    add(QStringLiteral("descriptionEdit"), m_descriptionEdit);
    add(QStringLiteral("cancel"), m_cancel);
    add(QStringLiteral("add"), m_add);
    // 内容列高度与滚动范围：内容比视口高时才会出现滚动
    lines << QStringLiteral("contentHeight=%1")
                 .arg(m_scroll->widget() != nullptr ? m_scroll->widget()->height() : 0);
    lines << QStringLiteral("scrollRange=%1").arg(verticalScrollRange());
    lines << QStringLiteral("goalType=%1").arg(goalType());
    lines << QStringLiteral("themeIsDark=%1").arg(Theme::isDark() ? 1 : 0);
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write(lines.join(QLatin1Char('\n')).toUtf8());
        file.write("\n");
    }
}

int AddGoalDialog::verticalScrollRange() const
{
    QScrollBar *bar = m_scroll != nullptr ? m_scroll->verticalScrollBar() : nullptr;
    return bar != nullptr ? bar->maximum() - bar->minimum() : 0;
}

int AddGoalDialog::verticalScrollValue() const
{
    QScrollBar *bar = m_scroll != nullptr ? m_scroll->verticalScrollBar() : nullptr;
    return bar != nullptr ? bar->value() - bar->minimum() : 0;
}

int AddGoalDialog::scrollContentHeight() const
{
    return m_scroll != nullptr && m_scroll->widget() != nullptr ? m_scroll->widget()->height() : 0;
}

QScrollArea *AddGoalDialog::scrollArea() const
{
    return m_scroll;
}

int AddGoalDialog::descriptionCardHeight() const
{
    return m_descriptionCard != nullptr ? m_descriptionCard->height() : 0;
}

bool AddGoalDialog::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType == QByteArrayLiteral("windows_generic_MSG")
        && eraseWindowBackgroundWithTheme(message, result)) {
        return true;
    }
    return QDialog::nativeEvent(eventType, message, result);
}

void AddGoalDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    Theme::registerThemeWindow(this);
    // 初始焦点指向标题输入框。
    m_titleEdit->setFocus();
    syncContentWidth();
}

void AddGoalDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    syncContentWidth();
}

void AddGoalDialog::confirmAdd()
{
    if (m_titleEdit->text().trimmed().isEmpty()) {
        MessageBoxWindow::information(this, QStringLiteral("提示"),
                                      QStringLiteral("请输入目标标题"));
        return;
    }
    accept();
}

int AddGoalDialog::contentColumnWidth() const
{
    const int scrollbar = m_scroll != nullptr && m_scroll->verticalScrollBar() != nullptr
                              ? m_scroll->verticalScrollBar()->width()
                              : 0;
    return qMax(0, m_scroll != nullptr ? m_scroll->viewport()->width() - scrollbar : 0);
}

void AddGoalDialog::syncContentWidth()
{
    if (m_scroll == nullptr || m_scroll->widget() == nullptr) {
        return;
    }
    const int width = contentColumnWidth();
    if (width > 0 && m_scroll->widget()->maximumWidth() != width) {
        m_scroll->widget()->setMaximumWidth(width);
    }
}

GoalDetailDialog::GoalDetailDialog(const AppContext &context, const GoalDetails &details,
                                   QWidget *parent)
    : QDialog(parent)
    , m_context(context)
    , m_goalId(details.id)
    , m_createdAtEpoch(details.createdAtEpoch)
    , m_elapsedSeconds(details.elapsedSeconds)
    , m_elapsedWithChildren(details.elapsedWithChildren)
    , m_form(GoalDetailValues{details.title, details.description, details.processAnalysis,
                              details.resultFeedback, details.goalType})
{
    setWindowTitle(QStringLiteral("目标详情"));
    // 非模态：详情开着时主窗口仍可操作
    setModal(false);
    // 先强制创建原生窗口，再登记主题窗口：标题栏暗色（DWM）必须在窗口第一次上屏前
    // 设置好，否则暗色主题下会先出现一帧浅色标题栏（"闪白"的后半段）。
    setAttribute(Qt::WA_NativeWindow, true);
    Theme::registerThemeWindow(this);
    setWindowRoundedCorners(this, true);
    // 让 Qt 自己按调色板填窗口底色（而不是等样式表 polish）：暗色主题下窗口第一帧
    // 就是主题底色，不会先闪一下系统默认的白底。
    QPalette dialogPalette = palette();
    dialogPalette.setColor(QPalette::Window, Theme::color(ThemeColor::Background));
    setPalette(dialogPalette);
    setAutoFillBackground(true);
    resize(kDialogWidth, kDialogHeight);
    // 居中于父窗口：居中到父窗口（无父则居中屏幕）
    if (parent != nullptr) {
        move(parent->window()->frameGeometry().center() - QPoint(width() / 2, height() / 2));
    }
    setStyleSheet(QStringLiteral("QDialog { background-color: %1; }")
                      .arg(Theme::color(ThemeColor::Background).name()));

    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(kDialogMargin, kDialogMargin, kDialogMargin, kDialogMargin);
    rootLayout->setSpacing(0);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    // 滚动条与统计页/设置页/目标页统一：ThinScrollBar（滑块常态 6px、悬停加宽到 10px，
    // 主题色自绘）+ 滚动槽常驻固定——滚动条出现与否、悬停与否都不改变内容位置。
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_scroll));
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    Theme::setTransparentBackground(m_scroll);
    rootLayout->addWidget(m_scroll);

    // 内容列用 ScrollSurface（整块不透明页面底 + WA_OpaquePaintEvent）：这是让
    // QScrollArea 走"缓存位块搬移"而不是"每步重画整页"的前提，详见该类的说明。
    // 对象名不能再用 scrollContent：应用级样式表里有
    // QWidget#scrollContent { background-color: transparent; }，会把这里重新变透明，
    // 滚动又会退化成整帧重绘。
    auto *content = new ScrollSurface;
    content->setObjectName(QStringLiteral("detailScrollContent"));
    // 内容列宽钉在"视口宽度 - 滚动槽"上（滚动槽常驻，这里把它的宽度显式扣掉）：
    // QScrollArea 的 widgetResizable 按内容 sizeHint 定宽，而子控件 sizeHint 会把
    // QTextEdit "装得下全文"的偏好宽度算进来（实测会多出 19px），卡片右缘就被裁掉。
    content->setMaximumWidth(contentColumnWidth());
    auto *contentLayout = new QVBoxLayout(content);
    // 右边距 8 与统计页一致（布局外边距=0,0,16,0；Qt 这边滚动槽
    // 常驻占了 10px，取 8 后"滚动槽 + 边距"与其它页面的观感一致）
    contentLayout->setContentsMargins(0, 0, kScrollContentRightMargin, 0);
    contentLayout->setSpacing(0);

    // ---- 元信息行：创建时间 + 累计时长 ----
    // 设计：时间文本（创建时间）外边距 0、时间文本外边距 4,0,0,0、
    // 时长文本外边距 8,0,0,0，三者同一行、左对齐。
    auto *metaRow = new QWidget(content);
    auto *metaLayout = new QHBoxLayout(metaRow);
    metaLayout->setContentsMargins(0, 0, 0, 0);
    metaLayout->setSpacing(0);
    metaLayout->addWidget(createMetaLabel(QStringLiteral("创建时间"), metaRow));
    metaLayout->addSpacing(4);
    m_timeLabel = createMetaLabel(createdAtText(), metaRow);
    metaLayout->addWidget(m_timeLabel);
    metaLayout->addSpacing(8);
    m_durationLabel = createMetaLabel(QString(), metaRow);
    metaLayout->addWidget(m_durationLabel);
    metaLayout->addStretch(1);
    m_metaRow = metaRow;
    contentLayout->addWidget(metaRow);
    contentLayout->addSpacing(6); // 外边距 0,0,0,6

    // ---- 标题行：圆点 + "目标标题" + 类型标签（Margin 24 起）----
    auto *titleRow = new QWidget(content);
    auto *titleLayout = new QHBoxLayout(titleRow);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(0);
    auto *titleDot = new QWidget(titleRow);
    titleDot->setFixedSize(5, 5);
    titleDot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 2px;")
                                .arg(Theme::color(ThemeColor::AccentColor).name()));
    titleLayout->addWidget(titleDot, 0, Qt::AlignVCenter);
    titleLayout->addSpacing(8);
    auto *titleLabel = new QLabel(QStringLiteral("目标标题"), titleRow);
    QFont titleFont = titleLabel->font();
    titleFont.setPixelSize(15);
    titleFont.setWeight(QFont::DemiBold);
    titleLabel->setFont(titleFont);
    titleLabel->setStyleSheet(QStringLiteral("color: %1;")
                                  .arg(Theme::color(ThemeColor::TextPrimary).name()));
    titleLayout->addWidget(titleLabel, 0, Qt::AlignVCenter);
    titleLayout->addSpacing(24); // 目标类型选择外边距="24,0,0,0"
    m_typeSelector = new GoalTypeSelector(titleRow);
    m_typeSelector->setType(details.goalType);
    titleLayout->addWidget(m_typeSelector, 0, Qt::AlignVCenter);
    titleLayout->addStretch(1);
    m_titleRow = titleRow;
    contentLayout->addWidget(titleRow);
    contentLayout->addSpacing(8); // 外边距 0,0,0,8

    // ---- 标题输入卡 ----
    m_titleEdit = createTitleEdit(details.title);
    m_titleCard = createInputCard(content);
    wrapInInputCard(m_titleCard, m_titleEdit, kTitleEditPadding);
    contentLayout->addWidget(m_titleCard);

    // ---- 描述 / 过程分析 / 结果反馈：每段都是 "20px 上间距 + 小标题 + 10px 间距 + 输入卡"
    // 这里取 20 / 10 原值即视觉一致：输入卡的投影绘制余量在控件矩形内，
    // 卡本体边缘就在布局间距处，不像阴影会向控件外扩散 2~3px。
    constexpr int kSectionGap = 20;
    constexpr int kHeaderGap = 10;

    m_descriptionEdit = createMultilineEdit(details.description);
    m_descriptionCard = createInputCard(content);
    wrapInInputCard(m_descriptionCard, m_descriptionEdit, kMultilineEditPadding);
    m_descriptionHeader = createSectionHeader(QStringLiteral("目标描述"), content);
    contentLayout->addSpacing(kSectionGap);
    contentLayout->addWidget(m_descriptionHeader);
    contentLayout->addSpacing(kHeaderGap);
    contentLayout->addWidget(m_descriptionCard);

    m_processEdit = createMultilineEdit(details.processAnalysis);
    m_processCard = createInputCard(content);
    wrapInInputCard(m_processCard, m_processEdit, kMultilineEditPadding);
    m_processHeader = createSectionHeader(QStringLiteral("过程分析（关键点）"), content);
    contentLayout->addSpacing(kSectionGap);
    contentLayout->addWidget(m_processHeader);
    contentLayout->addSpacing(kHeaderGap);
    contentLayout->addWidget(m_processCard);

    m_resultEdit = createMultilineEdit(details.resultFeedback);
    m_resultCard = createInputCard(content);
    wrapInInputCard(m_resultCard, m_resultEdit, kMultilineEditPadding);
    m_resultHeader = createSectionHeader(QStringLiteral("结果反馈"), content);
    contentLayout->addSpacing(kSectionGap);
    contentLayout->addWidget(m_resultHeader);
    contentLayout->addSpacing(kHeaderGap);
    contentLayout->addWidget(m_resultCard);

    // ---- 按钮行：Margin 0,30,0,24 + 右对齐 ----
    auto *buttonRow = new QHBoxLayout;
    buttonRow->setContentsMargins(0, 30, 0, 24);
    buttonRow->setSpacing(kDialogButtonSpacing);
    auto *openBoard = new DialogButton(QStringLiteral("打开分析板"), content);
    applyPillButtonStyle(openBoard, Theme::color(ThemeColor::HoverColor),
                         Theme::color(ThemeColor::TextSecondary));
    connect(openBoard, &QPushButton::clicked, this,
            [this]() { emit boardRequested(m_goalId); });
    buttonRow->addWidget(openBoard);
    buttonRow->addStretch(1);
    auto *cancel = new DialogButton(QStringLiteral("取消"), content);
    m_cancel = cancel;
    applyPillButtonStyle(cancel, Theme::color(ThemeColor::HoverColor),
                         Theme::color(ThemeColor::TextSecondary));
    m_save = new DialogButton(QStringLiteral("保存"), content);
    applyPillButtonStyle(m_save, Theme::color(ThemeColor::AccentColor), QColor(Qt::white));
    m_save->setDefault(true);
    buttonRow->addWidget(cancel);
    buttonRow->addWidget(m_save);
    contentLayout->addLayout(buttonRow);
    // 末尾留伸缩项：内容列被拉满视口高度时（表单比视口矮）由它吸收多余高度，
    // 而不是把四张输入卡撑高——布局不拉伸子元素的行为。
    contentLayout->addStretch(1);

    m_scroll->setWidget(content);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    // 保存不校验空标题（允许空标题保存）
    connect(m_save, &QPushButton::clicked, this, &GoalDetailDialog::saveAndClose);

    // 打开那一次的数据由 GoalsPage 的同一次快照带进来（四个字段与时长来自同一次解析），
    // 这里不再为时长单独读一遍——ADR-0054 的"每次用户动作一次解析"口径不变。
    updateDurationDisplay();
    // 目标时长变化订阅：详情窗打开期间目标时长变化即时反映。
    //
    // **不再每秒轮询**：累计时长只在会话落盘（`record_session`）时写进 goals.json；
    // 计时进行中文件并不会逐秒变化，所以原来的 1s 重读既不会让标签逐秒跳，还每秒付一次
    // 整份 goals.json 的解析（ADR-0001 / 0054 的单次动作口径）。现在只在 Watcher 判定
    // goals.json 真的变了（mtime + size + 内容哈希，见 data/DataChange.h；事件只是闸门，
    // ADR-0076）时问一次窄查询。`notifyStale()`（换数据目录）也会报 goals.json，照旧刷新。
    if (m_context.watcher != nullptr) {
        connect(m_context.watcher, &Watcher::dataChangedPaths, this,
                [this](const QVector<QString> &paths) {
                    if (anyPathChanged(paths, {m_context.goalsPath})) {
                        refreshDuration();
                    }
                });
    }
}

QString GoalDetailDialog::goalTitle() const
{
    return m_titleEdit->text().trimmed();
}

QString GoalDetailDialog::description() const
{
    return m_descriptionEdit->toPlainText().trimmed();
}

QString GoalDetailDialog::processAnalysis() const
{
    return m_processEdit->toPlainText().trimmed();
}

QString GoalDetailDialog::resultFeedback() const
{
    return m_resultEdit->toPlainText().trimmed();
}

int GoalDetailDialog::goalType() const
{
    return m_typeSelector->goalType();
}

GoalDetailValues GoalDetailDialog::currentValues() const
{
    // 四个文本字段仍按旧口径 trim：详情窗保存的语义没变（空标题仍允许）。
    return GoalDetailValues{goalTitle(), description(), processAnalysis(), resultFeedback(),
                            goalType()};
}

void GoalDetailDialog::setSaveHandler(GoalDetailSaveHandler handler)
{
    m_saveHandler = std::move(handler);
}

void GoalDetailDialog::appendDescription(const QString &text)
{
    m_descriptionEdit->moveCursor(QTextCursor::End);
    m_descriptionEdit->insertPlainText(text);
}

void GoalDetailDialog::focusDescription()
{
    m_descriptionEdit->setFocus();
}

int GoalDetailDialog::verticalScrollRange() const
{
    QScrollBar *bar = m_scroll != nullptr ? m_scroll->verticalScrollBar() : nullptr;
    return bar != nullptr ? bar->maximum() - bar->minimum() : 0;
}

QScrollArea *GoalDetailDialog::scrollArea() const
{
    return m_scroll;
}

qint64 GoalDetailDialog::debugDurationRefreshMicros(int iterations)
{
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < iterations; ++i) {
        refreshDuration();
    }
    return iterations > 0 ? timer.nsecsElapsed() / 1000 / iterations : 0;
}

qint64 GoalDetailDialog::durationLoads() const
{
    return m_durationLoads;
}

QString GoalDetailDialog::durationLabelText() const
{
    return m_durationLabel != nullptr ? m_durationLabel->text() : QString();
}

QTextEdit *GoalDetailDialog::descriptionEdit() const
{
    return m_descriptionEdit;
}

int GoalDetailDialog::descriptionCardHeight() const
{
    return m_descriptionCard != nullptr ? m_descriptionCard->height() : 0;
}

void GoalDetailDialog::debugSave(const QString &titleSuffix, int type)
{
    m_titleEdit->setText(m_titleEdit->text() + titleSuffix);
    m_typeSelector->setType(type);
    saveAndClose();
}

void GoalDetailDialog::dumpGeometry(const QString &path) const
{
    QStringList lines;
    lines << QStringLiteral("dialog %1x%2").arg(width()).arg(height());
    auto add = [&lines](const QString &name, const QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        const QRect rect(widget->mapTo(widget->window(), QPoint(0, 0)), widget->size());
        lines << QStringLiteral("%1 x=%2 y=%3 w=%4 h=%5")
                     .arg(name)
                     .arg(rect.x())
                     .arg(rect.y())
                     .arg(rect.width())
                     .arg(rect.height());
    };
    add(QStringLiteral("scroll"), m_scroll);
    add(QStringLiteral("scrollViewport"), m_scroll->viewport());
    add(QStringLiteral("scrollContent"), m_scroll->widget());
    add(QStringLiteral("metaRow"), m_metaRow);
    add(QStringLiteral("titleRow"), m_titleRow);
    add(QStringLiteral("descriptionHeader"), m_descriptionHeader);
    add(QStringLiteral("processHeader"), m_processHeader);
    add(QStringLiteral("resultHeader"), m_resultHeader);
    add(QStringLiteral("titleCard"), m_titleCard);
    add(QStringLiteral("titleEdit"), m_titleEdit);
    add(QStringLiteral("descriptionCard"), m_descriptionCard);
    add(QStringLiteral("descriptionEdit"), m_descriptionEdit);
    add(QStringLiteral("processCard"), m_processCard);
    add(QStringLiteral("processEdit"), m_processEdit);
    add(QStringLiteral("resultCard"), m_resultCard);
    add(QStringLiteral("resultEdit"), m_resultEdit);
    add(QStringLiteral("cancel"), m_cancel);
    add(QStringLiteral("save"), m_save);
    add(QStringLiteral("durationLabel"), m_durationLabel);
    add(QStringLiteral("typeSelector"), m_typeSelector);
    // 关键约束（版式还原时最容易踩的两个坑：输入框高度与内容列高度）
    auto addConstraints = [&lines](const QString &name, const QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        lines << QStringLiteral("%1 h=%2 hint=%3 minHint=%4")
                     .arg(name)
                     .arg(widget->height())
                     .arg(widget->sizeHint().height())
                     .arg(widget->minimumSizeHint().height());
    };
    addConstraints(QStringLiteral("titleCard"), m_titleCard);
    addConstraints(QStringLiteral("titleEdit"), m_titleEdit);
    addConstraints(QStringLiteral("resultCard"), m_resultCard);
    addConstraints(QStringLiteral("content"), m_scroll->widget());
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        file.write(lines.join(QLatin1Char('\n')).toUtf8());
        file.write("\n");
    }
}

bool GoalDetailDialog::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType == QByteArrayLiteral("windows_generic_MSG")
        && eraseWindowBackgroundWithTheme(message, result)) {
        return true;
    }
    return QDialog::nativeEvent(eventType, message, result);
}

void GoalDetailDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    // 标题栏跟随主题（注册主题窗口）
    Theme::registerThemeWindow(this);
    // 初始焦点指向标题框（详情窗同为目标标题输入框）。
    // 只留光标：Qt 的 QLineEdit 在键盘焦点进入时会默认全选，详情页打开时不需要蓝色选中态。
    m_titleEdit->setFocus();
    m_titleEdit->deselect();
    m_titleEdit->setCursorPosition(m_titleEdit->text().size());
    QTimer::singleShot(0, this, [this]() {
        if (m_titleEdit != nullptr) {
            m_titleEdit->deselect();
            m_titleEdit->setCursorPosition(m_titleEdit->text().size());
        }
    });
    syncContentWidth();
}

void GoalDetailDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    syncContentWidth();
}

void GoalDetailDialog::saveAndClose()
{
    const GoalDetailValues current = currentValues();
    const quint32 changedMask = m_form.dirtyMask(current);
    // 没有改动：不调写端口（不落盘、不刷新），行为与旧版"空保存"一致（ADR-0029）。
    if (changedMask == 0) {
        accept();
        return;
    }

    if (m_saveHandler) {
        GoalDetailSaveRequest request;
        request.goalId = m_goalId;
        request.changedMask = changedMask;
        request.values = current;
        // 失败（句柄没拿到 / 核心拒绝 / 目标已不存在）时调用方已经提示过错误；
        // 这里保留草稿与窗口，用户可以直接改完重试（ADR-0164）。
        if (!m_saveHandler(request)) {
            return;
        }
        m_form.markSaved(current);
    }
    // 关闭（非模态下 close() 即触发 WA_DeleteOnClose 回收）
    accept();
}

int GoalDetailDialog::contentColumnWidth() const
{
    const int scrollbar = m_scroll->verticalScrollBar() != nullptr
                              ? m_scroll->verticalScrollBar()->width()
                              : 0;
    return qMax(0, m_scroll->viewport()->width() - scrollbar);
}

void GoalDetailDialog::syncContentWidth()
{
    if (m_scroll == nullptr || m_scroll->widget() == nullptr) {
        return;
    }
    const int width = contentColumnWidth();
    if (width > 0 && m_scroll->widget()->maximumWidth() != width) {
        m_scroll->widget()->setMaximumWidth(width);
    }
}

QString GoalDetailDialog::createdAtText() const
{
    if (m_createdAtEpoch <= 0) {
        return QString();
    }
    return QDateTime::fromSecsSinceEpoch(m_createdAtEpoch)
        .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

QString GoalDetailDialog::formatDuration(int totalSeconds)
{
    return formatDurationLong(totalSeconds);
}

void GoalDetailDialog::updateDurationDisplay()
{
    if (m_elapsedWithChildren <= 0) {
        m_durationLabel->clear();
        return;
    }
    const int childrenTime = m_elapsedWithChildren - m_elapsedSeconds;
    if (childrenTime > 0) {
        m_durationLabel->setText(QStringLiteral("累计时长 %1（本目标 %2 + 子目标 %3）")
                                     .arg(formatDuration(m_elapsedWithChildren),
                                          formatDuration(m_elapsedSeconds),
                                          formatDuration(childrenTime)));
    } else {
        m_durationLabel->setText(
            QStringLiteral("累计时长 %1").arg(formatDuration(m_elapsedWithChildren)));
    }
}

void GoalDetailDialog::refreshDuration()
{
    ++m_durationLoads;
    const GoalDurations durations = m_context.goals->durations(m_goalId);
    if (!durations.found) {
        return;
    }
    m_elapsedSeconds = durations.elapsedSeconds;
    m_elapsedWithChildren = durations.elapsedWithChildren;
    updateDurationDisplay();
}

} // namespace jiwei
