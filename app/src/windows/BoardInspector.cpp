#include "windows/BoardInspector.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEnterEvent>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPair>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>

#include "controls/CustomComboBox.h"
#include "controls/FlowLayout.h"
#include "controls/HoverEffects.h" // ThinScrollBar：与时间线/目标页同一根
#include "controls/LayoutSettle.h"
#include "controls/MiniSwitch.h"
#include "controls/PanelHandle.h"
#include "data/TimelineAttachments.h"
#include "theme/Theme.h"
#include "windows/BoardCardStyle.h"
#include "windows/BoardFrameItem.h" // 区域色（tone → 颜色）
#include "windows/BoardSource.h"
#include "windows/BoardTemplates.h"
#include "windows/BoardTypography.h"
#include "windows/BoardWriteBack.h"

namespace jiwei
{

namespace
{

/// 一条线此刻画出来的颜色：用户自选色优先，空时回退到类型默认色。
QColor linkInk(const BoardLink &link)
{
    if (!link.color.isEmpty()) {
        const QColor custom(link.color);
        if (custom.isValid()) {
            return custom;
        }
    }
    return boardLinkKindColor(link.kind);
}

/// 8px 的关系色圆点（2x 画再标 DPR，高分屏上边缘不糊）。
QIcon relationDot(const QColor &color)
{
    QPixmap pixmap(16, 16);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(QRectF(1.0, 1.0, 6.0, 6.0));
    return QIcon(pixmap);
}

/// 区域颜色的色点：圆形色块，选中时外圈加粗并画一个对勾；悬停时描边用强调色。
class FrameColorSwatch : public QAbstractButton
{
public:
    explicit FrameColorSwatch(const QColor &color, QWidget *parent = nullptr)
        : QAbstractButton(parent)
        , m_color(color)
    {
        setFixedSize(20, 20);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        setToolTip(color.name(QColor::HexRgb).toUpper());
    }

    QColor color() const { return m_color; }

    void setChosen(bool chosen)
    {
        if (m_chosen == chosen) {
            return;
        }
        m_chosen = chosen;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPen ring(Theme::color(ThemeColor::BorderColor), 1.0);
        if (m_chosen) {
            ring = QPen(Theme::color(ThemeColor::TextPrimary), 2.0);
        } else if (underMouse()) {
            ring = QPen(Theme::color(ThemeColor::AccentColor), 1.4);
        }
        painter.setPen(ring);
        painter.setBrush(m_color);
        painter.drawEllipse(outer);
        if (!m_chosen) {
            return;
        }
        const QColor ink = m_color.lightness() > 150 ? QColor(0x11, 0x18, 0x27)
                                                     : QColor(Qt::white);
        QPainterPath check;
        check.moveTo(5.0, 10.0);
        check.lineTo(8.4, 13.4);
        check.lineTo(14.5, 6.5);
        painter.setPen(QPen(ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(check);
    }

    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }

private:
    QColor m_color;
    bool m_chosen = false;
};

/// 右栏一行最多显示这么多像素的正文；再长的内容只做省略，不在侧栏里换行铺开。
constexpr int kInspectorPreviewWidth = 188;

/// 侧栏的一行预览：压成一行、超宽省略。完整内容放在行的 tooltip 里，点行仍会居中卡片。
QString inspectorPreview(const QString &text)
{
    const QString oneLine = text.simplified();
    if (oneLine.isEmpty()) {
        return QStringLiteral("（空）");
    }
    return QFontMetrics(board_type::font(board_type::kBody))
        .elidedText(oneLine, Qt::ElideRight, kInspectorPreviewWidth);
}

/// 区域面板的尺寸读数：选中面板与“只改大小”的轻路径共用这一份文案。
QString frameSummaryText(const BoardFrame &frame)
{
    return QStringLiteral("已选 1 个区域 · %1 × %2\n拖右下角改大小；双击标题也能改名。")
        .arg(qRound(frame.rect.width()))
        .arg(qRound(frame.rect.height()));
}

/// 已展开分组的行内容指纹。搜索/改字/写回都会走刷新；指纹没变就不重挂一行，
/// 避免“只是重画了一下右栏”也整组换控件（收起的分组不参与）。
quint64 inspectorCardsSignature(const QVector<BoardCard> &cards)
{
    quint64 hash = 1469598103934665603ULL;
    const auto mix = [&hash](quint64 value) {
        hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    };
    for (const BoardCard &card : cards) {
        mix(static_cast<quint64>(qHash(card.id)));
        mix(static_cast<quint64>(qHash(card.text)));
        mix(static_cast<quint64>(qHash(card.label)));
        mix(static_cast<quint64>(card.role));
        mix(static_cast<quint64>(int(card.writeBack.kind)));
        mix(static_cast<quint64>(qHash(card.writeBack.text)));
        mix(static_cast<quint64>(qHash(card.writeBack.label)));
    }
    return hash;
}

QString inspectorCardStyle(BoardCardRole role)
{
    return QStringLiteral("QFrame#inspectorCard { background:%1; border:1px solid %2;"
                          " border-left:3px solid %3; border-radius:8px; }"
                          "QFrame#inspectorCard:hover { border-top-color: palette(highlight);"
                          " border-right-color: palette(highlight);"
                          " border-bottom-color: palette(highlight); }")
        .arg(Theme::color(ThemeColor::CardBackground).name(),
             Theme::color(ThemeColor::BorderColor).name(), boardCardRoleColor(role).name());
}

/// 右栏的一张卡：点一下选中并居中那张卡。
///
/// 行按 card id 复用：一次内容变化只 `update()` 这一行，不销毁/重建整组控件。
class InspectorCard : public QFrame
{
public:
    InspectorCard(BoardCardRole role, const QString &text, const QString &meta,
                  std::function<void()> pick, QWidget *parent = nullptr)
        : QFrame(parent)
        , m_pick(std::move(pick))
        , m_role(role)
    {
        setObjectName(QStringLiteral("inspectorCard"));
        setCursor(Qt::PointingHandCursor);
        // 组的名字已经在上面那条小标题里，行内不再重复一遍类型名；左侧 3px 色条
        // 接着类型色，扫一眼就能分出便签/问题/假设/结论/行动。
        setStyleSheet(inspectorCardStyle(role));
        m_layout = new QVBoxLayout(this);
        m_layout->setContentsMargins(11, 8, 10, 9);
        m_layout->setSpacing(4);
        m_body = new QLabel(text, this);
        m_body->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        m_body->setWordWrap(false);
        m_body->setStyleSheet(QStringLiteral("color:%1;")
                                  .arg(Theme::color(ThemeColor::TextPrimary).name()));
        board_type::apply(m_body, board_type::kBody);
        m_layout->addWidget(m_body);
        setMeta(meta);
    }

    /// 同一张卡的内容就地换掉；不重建控件，也不动它在组里的位置。
    void update(BoardCardRole role, const QString &text, const QString &meta,
                const QString &tooltip)
    {
        const bool metaSame = meta.isEmpty() ? (m_meta == nullptr)
                                             : (m_meta != nullptr && m_meta->text() == meta);
        if (m_role == role && m_body->text() == text && metaSame
            && toolTip() == tooltip) {
            return;
        }
        if (m_role != role) {
            m_role = role;
            setStyleSheet(inspectorCardStyle(role));
        }
        if (m_body->text() != text) {
            m_body->setText(text);
        }
        setMeta(meta);
        setToolTip(tooltip);
    }

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_pick) {
            m_pick();
            event->accept();
            return;
        }
        QFrame::mouseReleaseEvent(event);
    }

private:
    void setMeta(const QString &meta)
    {
        if (meta.isEmpty()) {
            if (m_meta != nullptr) {
                m_layout->removeWidget(m_meta);
                m_meta->hide();
                m_meta->deleteLater();
                m_meta = nullptr;
            }
            return;
        }
        if (m_meta == nullptr) {
            m_meta = new QLabel(this);
            m_meta->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            m_meta->setWordWrap(true);
            m_meta->setStyleSheet(QStringLiteral("color:%1;")
                                      .arg(board_type::mutedInk().name()));
            board_type::apply(m_meta, board_type::kMicro);
            m_layout->addWidget(m_meta);
        }
        if (m_meta->text() != meta) {
            m_meta->setText(meta);
        }
        m_meta->show();
    }

    std::function<void()> m_pick;
    BoardCardRole m_role = BoardCardRole::Note;
    QVBoxLayout *m_layout = nullptr;
    QLabel *m_body = nullptr;
    QLabel *m_meta = nullptr;
};

/// 右侧编辑面板的标题行：整行可点，收起/展开不要求恰好点中 20×20 的箭头。
/// 行里的文字与箭头都设成鼠标穿透，点击由这一行统一接住；悬停时整行有浅底。
class InspectorPanelTitleRow : public QFrame
{
public:
    explicit InspectorPanelTitleRow(QWidget *parent = nullptr)
        : QFrame(parent)
    {
        setObjectName(QStringLiteral("inspectorPanelTitleRow"));
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setStyleSheet(
            QStringLiteral("QFrame#inspectorPanelTitleRow { background:transparent; border:none;"
                           " border-radius:6px; }"
                           "QFrame#inspectorPanelTitleRow:hover { background:%1; }")
                .arg(Theme::color(ThemeColor::HoverColor).name()));
    }

    std::function<void()> clicked;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos())) {
            if (clicked) {
                clicked();
            }
            event->accept();
            return;
        }
        QFrame::mouseReleaseEvent(event);
    }
};

/// 右栏的类型分组标题：箭头 + 类型色点 + 名字 + 数量；整行可点，收起/展开。
/// 标题只建一次，之后用 `setState()` 改字；展开/收起不再重建整列。
class InspectorGroupHeader : public QFrame
{
public:
    InspectorGroupHeader(BoardCardRole role, std::function<void()> toggle,
                         QWidget *parent = nullptr)
        : QFrame(parent)
        , m_toggle(std::move(toggle))
        , m_roleLabel(boardCardRoleLabel(role))
    {
        setObjectName(QStringLiteral("inspectorGroupHeader"));
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setStyleSheet(
            QStringLiteral("QFrame#inspectorGroupHeader { background:transparent;"
                           " border:none; border-radius:7px; }"
                           "QFrame#inspectorGroupHeader:hover { background:%1; }")
                .arg(Theme::color(ThemeColor::HoverColor).name()));

        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(4, 4, 6, 4);
        layout->setSpacing(6);

        m_chevron = new QLabel(this);
        m_chevron->setFixedWidth(10);
        m_chevron->setAlignment(Qt::AlignCenter);
        m_chevron->setStyleSheet(QStringLiteral("color:%1;")
                                     .arg(board_type::mutedInk().name()));
        board_type::apply(m_chevron, board_type::kLabel, QFont::DemiBold);

        auto *dot = new QLabel(this);
        dot->setFixedSize(6, 6);
        dot->setStyleSheet(QStringLiteral("background:%1; border-radius:3px;")
                               .arg(boardCardRoleColor(role).name()));

        m_name = new QLabel(this);
        m_name->setStyleSheet(QStringLiteral("color:%1;")
                                  .arg(Theme::color(ThemeColor::TextSecondary).name()));
        board_type::apply(m_name, board_type::kBody, QFont::DemiBold);

        for (QLabel *label : {m_chevron, dot, m_name}) {
            label->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        }
        layout->addWidget(m_chevron);
        layout->addWidget(dot);
        layout->addWidget(m_name);
        layout->addStretch(1);
        setState(0, true);
    }

    void setState(int count, bool collapsed)
    {
        m_chevron->setText(collapsed ? QStringLiteral("▸") : QStringLiteral("▾"));
        m_name->setText(QStringLiteral("%1 · %2").arg(m_roleLabel).arg(count));
        setToolTip(collapsed ? QStringLiteral("展开「%1」").arg(m_roleLabel)
                             : QStringLiteral("收起「%1」").arg(m_roleLabel));
    }

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && m_toggle) {
            m_toggle();
            event->accept();
            return;
        }
        QFrame::mouseReleaseEvent(event);
    }

private:
    std::function<void()> m_toggle;
    QString m_roleLabel;
    QLabel *m_chevron = nullptr;
    QLabel *m_name = nullptr;
};

} // namespace

bool BoardInspectorSelection::samePanel(const BoardInspectorSelection &other) const
{
    if (kind != other.kind) {
        return false;
    }
    switch (kind) {
    case Kind::None:
        return true;
    case Kind::Frame:
        // 区域面板显示标题、尺寸与颜色；改大小/改名/改色都要重画。
        return frame.id == other.frame.id && frame.rect == other.frame.rect
            && frame.title == other.frame.title && frame.tone == other.frame.tone
            && frame.color == other.frame.color;
    case Kind::Link:
        return link == other.link && linkFrom == other.linkFrom && linkTo == other.linkTo;
    case Kind::Card:
        // 卡面正文/位置变化不进右栏；只有 id、种类、角色、文本、正文样式与写回凭据影响工具面板。
        return card.id == other.card.id && card.kind == other.card.kind
            && card.role == other.card.role && card.text == other.card.text
            && card.textSize == other.card.textSize && card.textColor == other.card.textColor
            && card.textBold == other.card.textBold && card.textItalic == other.card.textItalic
            && card.textAlign == other.card.textAlign
            && card.writeBack.kind == other.card.writeBack.kind;
    case Kind::Mixed:
        return cardCount == other.cardCount && linkCount == other.linkCount
            && frameCount == other.frameCount;
    }
    return false;
}

BoardInspector::BoardInspector(QWidget *parent)
    : QFrame(parent)
{
    buildUi();
    // 初始也是“没有选中”的一档：不能把装配时的默认可见性直接露出来
    // （类型 / 关系 / 线条 / 写回按钮会全挂在一个空选中面板上）。
    applySelection();
}

void BoardInspector::buildUi()
{
    setObjectName(QStringLiteral("boardInspector"));
    setFixedWidth(280);
    // 与时间线窗的右栏一样：底色跟卡片，左边一条分隔线。
    setStyleSheet(
        QStringLiteral("QFrame#boardInspector { background:%1; border-left:1px solid %2; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);

    auto *titleRow = new QWidget(this);
    auto *titleRowLayout = new QHBoxLayout(titleRow);
    titleRowLayout->setContentsMargins(0, 0, 0, 0);
    titleRowLayout->setSpacing(6);
    auto *collapse = makePanelCollapseButton(QStringLiteral("›"), QStringLiteral("收起卡片栏"),
                                             titleRow);
    connect(collapse, &QPushButton::clicked, this, &BoardInspector::collapseRequested);
    titleRowLayout->addWidget(collapse);
    auto *title = new QLabel(QStringLiteral("编辑"), titleRow);
    title->setStyleSheet(QStringLiteral("color:%1;")
                             .arg(Theme::color(ThemeColor::TextPrimary).name()));
    board_type::apply(title, board_type::kSectionTitle, QFont::DemiBold);
    titleRowLayout->addWidget(title);
    titleRowLayout->addStretch(1);
    layout->addWidget(titleRow);
    auto *hint = new QLabel(QStringLiteral("选中卡片 / 区域 / 连线后在这里编辑；下方按类型查看卡片一览。"), this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(hint, board_type::kLabel);
    layout->addWidget(hint);

    m_selectionPanel = new QFrame(this);
    m_selectionPanel->setObjectName(QStringLiteral("boardSelectionPanel"));
    m_selectionPanel->setStyleSheet(
        QStringLiteral("QFrame#boardSelectionPanel { background:%1; border:1px solid %2;"
                       " border-radius:12px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    auto *panelLayout = new QVBoxLayout(m_selectionPanel);
    panelLayout->setContentsMargins(12, 10, 12, 12);
    panelLayout->setSpacing(8);

    auto *panelTitleRow = new InspectorPanelTitleRow(m_selectionPanel);
    m_selectionTitleRow = panelTitleRow;
    panelTitleRow->clicked = [this]() { toggleEditPanel(selectionEditKey()); };
    auto *panelTitleLayout = new QHBoxLayout(panelTitleRow);
    panelTitleLayout->setContentsMargins(0, 0, 0, 0);
    panelTitleLayout->setSpacing(6);
    m_selectionTitle = new QLabel(QStringLiteral("卡片"), panelTitleRow);
    m_selectionTitle->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_selectionTitle->setStyleSheet(QStringLiteral("color:%1;")
                                        .arg(Theme::color(ThemeColor::TextPrimary).name()));
    board_type::apply(m_selectionTitle, board_type::kControl, QFont::DemiBold);
    m_selectionCollapse = new QPushButton(QStringLiteral("▾"), panelTitleRow);
    m_selectionCollapse->setCursor(Qt::PointingHandCursor);
    m_selectionCollapse->setFixedSize(20, 20);
    m_selectionCollapse->setFocusPolicy(Qt::NoFocus);
    // 箭头只是提示：点击一律交给整行，20×20 的小按钮不再单独接事件。
    m_selectionCollapse->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_selectionCollapse->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:5px; padding:0; }"
                       "QPushButton:hover { background:%2; }")
            .arg(board_type::mutedInk().name(), Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(m_selectionCollapse, board_type::kLabel, QFont::DemiBold);
    panelTitleLayout->addWidget(m_selectionTitle);
    panelTitleLayout->addStretch(1);
    panelTitleLayout->addWidget(m_selectionCollapse);
    panelLayout->addWidget(panelTitleRow);

    m_selectionBody = new QWidget(m_selectionPanel);
    auto *bodyLayout = new QVBoxLayout(m_selectionBody);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(9);
    panelLayout->addWidget(m_selectionBody);

    // 属性统一成“小标题 + 一行控件”：小标题用 10px 灰字，控件铺满一行。
    // 整块（而不是只藏控件）一起显隐，默认状态不留一条空行。
    const auto makeField = [this](const QString &caption, QWidget *control) {
        auto *field = new QWidget(m_selectionBody);
        auto *fieldLayout = new QVBoxLayout(field);
        fieldLayout->setContentsMargins(0, 0, 0, 0);
        fieldLayout->setSpacing(4);
        auto *label = new QLabel(caption, field);
        label->setStyleSheet(QStringLiteral("color:%1;")
                                 .arg(board_type::mutedInk().name()));
        board_type::apply(label, board_type::kMicro, QFont::DemiBold);
        fieldLayout->addWidget(label);
        fieldLayout->addWidget(control);
        return field;
    };

    m_cardTextEdit = new QPlainTextEdit(m_selectionBody);
    m_cardTextEdit->setPlaceholderText(QStringLiteral("卡片文本"));
    m_cardTextEdit->setFixedHeight(72);
    m_cardTextEdit->setTabChangesFocus(true);
    m_cardTextEdit->setStyleSheet(
        QStringLiteral("QPlainTextEdit { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:4px 7px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    board_type::apply(m_cardTextEdit, board_type::kControl);
    m_cardTextEdit->installEventFilter(this);
    m_cardTextField = makeField(QStringLiteral("文本"), m_cardTextEdit);
    bodyLayout->addWidget(m_cardTextField);

    // 正文样式：字号 / 颜色 / 加粗斜体 / 对齐。只在便签上出现——引用卡没有可编辑正文。
    m_cardStyleBlock = new QWidget(m_selectionBody);
    auto *styleBlockLayout = new QVBoxLayout(m_cardStyleBlock);
    styleBlockLayout->setContentsMargins(0, 0, 0, 0);
    styleBlockLayout->setSpacing(4);

    auto *styleCaption = new QLabel(QStringLiteral("文字样式"), m_cardStyleBlock);
    styleCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(styleCaption, board_type::kMicro, QFont::DemiBold);
    styleBlockLayout->addWidget(styleCaption);

    const auto styleToggle = [](QPushButton *button) {
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(28);
        button->setCheckable(true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 4px; }"
                           "QPushButton:hover { background:%4; }"
                           "QPushButton:checked { background:%5; border-color:%5; color:#FFFFFF; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextSecondary).name(),
                     Theme::color(ThemeColor::BorderColor).name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::AccentColor).name()));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
    };

    // 字号：四档常用值；标准一档就是主题正文档（12px）。
    auto *sizeRow = new QWidget(m_cardStyleBlock);
    auto *sizeLayout = new QHBoxLayout(sizeRow);
    sizeLayout->setContentsMargins(0, 0, 0, 0);
    sizeLayout->setSpacing(4);
    const QVector<QPair<QString, int>> textSizes = {
        {QStringLiteral("小"), 11},
        {QStringLiteral("标准"), 0}, // 0 = 跟随主题正文档（12px）
        {QStringLiteral("大"), 15},
        {QStringLiteral("特大"), 18},
    };
    for (const auto &entry : textSizes) {
        auto *button = new QPushButton(entry.first, sizeRow);
        button->setAutoExclusive(true);
        styleToggle(button);
        button->setToolTip(QStringLiteral("正文 %1 px")
                               .arg(entry.second <= 0 ? board_type::kBody : entry.second));
        connect(button, &QPushButton::clicked, this, [this, size = entry.second]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
                emit cardTextSizeChangeRequested(m_selection.card.id, size);
            }
        });
        m_cardTextSizeButtons.append(button);
        m_cardTextSizeValues.append(entry.second);
        sizeLayout->addWidget(button, 1);
    }
    styleBlockLayout->addWidget(sizeRow);

    // 颜色：跟随主题（默认）+ 五个常用色 + 自定义取色器。
    auto *cardColorRow = new QWidget(m_cardStyleBlock);
    auto *cardColorLayout = new QHBoxLayout(cardColorRow);
    cardColorLayout->setContentsMargins(0, 0, 0, 0);
    cardColorLayout->setSpacing(4);

    m_cardTextDefaultColor = new QPushButton(QStringLiteral("默认"), cardColorRow);
    m_cardTextDefaultColor->setCursor(Qt::PointingHandCursor);
    m_cardTextDefaultColor->setCheckable(true);
    m_cardTextDefaultColor->setFixedHeight(20);
    m_cardTextDefaultColor->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:6px; padding:0 6px; }"
                       "QPushButton:hover { background:%4; }"
                       "QPushButton:checked { background:%5; border-color:%5; color:#FFFFFF; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 Theme::color(ThemeColor::AccentColor).name()));
    board_type::apply(m_cardTextDefaultColor, board_type::kMicro, QFont::Medium);
    m_cardTextDefaultColor->setToolTip(QStringLiteral("跟随主题的正文颜色"));
    connect(m_cardTextDefaultColor, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit cardTextColorChangeRequested(m_selection.card.id, QColor());
        }
    });
    cardColorLayout->addWidget(m_cardTextDefaultColor);

    const QVector<QColor> textInks = {
        QColor(0xEF, 0x44, 0x44), // 红
        QColor(0xF5, 0x9E, 0x0B), // 橙
        QColor(0x10, 0xB9, 0x81), // 绿
        QColor(0x3B, 0x82, 0xF6), // 蓝
        QColor(0x7C, 0x3A, 0xED), // 紫
    };
    for (const QColor &color : textInks) {
        auto *swatch = new FrameColorSwatch(color, cardColorRow);
        connect(swatch, &QAbstractButton::clicked, this, [this, color]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
                emit cardTextColorChangeRequested(m_selection.card.id, color);
            }
        });
        m_cardTextColorSwatches.append(swatch);
        cardColorLayout->addWidget(swatch);
    }
    cardColorLayout->addStretch(1);

    m_cardTextCustomColor = new QPushButton(QStringLiteral("自定义…"), cardColorRow);
    m_cardTextCustomColor->setCursor(Qt::PointingHandCursor);
    m_cardTextCustomColor->setFixedHeight(22);
    m_cardTextCustomColor->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 6px; }"
                       "QPushButton:hover { background:%4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(m_cardTextCustomColor, board_type::kMicro, QFont::Medium);
    connect(m_cardTextCustomColor, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit cardTextColorPickRequested(m_selection.card.id);
        }
    });
    cardColorLayout->addWidget(m_cardTextCustomColor);
    styleBlockLayout->addWidget(cardColorRow);

    // 加粗 / 斜体 / 左中右：与字号同一条 28px 行，五个等宽。
    auto *styleRow = new QWidget(m_cardStyleBlock);
    auto *styleRowLayout = new QHBoxLayout(styleRow);
    styleRowLayout->setContentsMargins(0, 0, 0, 0);
    styleRowLayout->setSpacing(4);

    const auto addStyleToggle = [&](const QString &label, const QString &tooltip,
                                    QFont::Weight weight, bool italic) -> QPushButton * {
        auto *button = new QPushButton(label, styleRow);
        styleToggle(button);
        QFont font = button->font();
        font.setWeight(weight);
        font.setItalic(italic);
        button->setFont(font);
        button->setToolTip(tooltip);
        styleRowLayout->addWidget(button, 1);
        return button;
    };

    m_cardTextBoldButton = addStyleToggle(QStringLiteral("粗"), QStringLiteral("加粗"),
                                          QFont::DemiBold, false);
    connect(m_cardTextBoldButton, &QPushButton::clicked, this, [this](bool checked) {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit cardTextBoldChangeRequested(m_selection.card.id, checked);
        }
    });
    m_cardTextItalicButton = addStyleToggle(QStringLiteral("斜"), QStringLiteral("斜体"),
                                            QFont::Normal, false);
    connect(m_cardTextItalicButton, &QPushButton::clicked, this, [this](bool checked) {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit cardTextItalicChangeRequested(m_selection.card.id, checked);
        }
    });
    const QVector<QPair<QString, BoardTextAlign>> textAligns = {
        {QStringLiteral("左"), BoardTextAlign::Left},
        {QStringLiteral("中"), BoardTextAlign::Center},
        {QStringLiteral("右"), BoardTextAlign::Right},
    };
    for (const auto &entry : textAligns) {
        auto *button = addStyleToggle(entry.first, QStringLiteral("正文对齐"), QFont::Normal, false);
        button->setAutoExclusive(true);
        connect(button, &QPushButton::clicked, this, [this, align = entry.second]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
                emit cardTextAlignChangeRequested(m_selection.card.id, align);
            }
        });
        m_cardTextAlignButtons.append(button);
    }
    styleBlockLayout->addWidget(styleRow);
    bodyLayout->addWidget(m_cardStyleBlock);

    auto *roleCombo = new CustomComboBox(m_selectionBody);
    m_roleCombo = roleCombo;    for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                     BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                     BoardCardRole::Action}) {
        m_roleCombo->addItem(boardCardRoleLabel(role));
    }
    m_roleCombo->setFont(board_type::font(board_type::kControl));
    roleCombo->setTextPixelSize(board_type::kControl);
    roleCombo->setFieldAppearance(ThemeColor::CardBackground, ThemeColor::BorderColor);
    m_roleCombo->setFixedHeight(30);
    connect(m_roleCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_updating || m_selection.kind != BoardInspectorSelection::Kind::Card) {
            return;
        }
        if (index >= 0 && index <= 4) {
            emit cardRoleChangeRequested(m_selection.card.id, static_cast<BoardCardRole>(index));
        }
    });
    m_roleField = makeField(QStringLiteral("类型"), roleCombo);
    bodyLayout->addWidget(m_roleField);

    // 连线：创建时只选方向（单向 / 双向）；文本、颜色、粗细在选中线后改。
    m_linkBlock = new QWidget(m_selectionBody);
    auto *linkBlockLayout = new QVBoxLayout(m_linkBlock);
    linkBlockLayout->setContentsMargins(0, 0, 0, 0);
    linkBlockLayout->setSpacing(4);

    auto *linkCaption = new QLabel(QStringLiteral("连线"), m_linkBlock);
    linkCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(linkCaption, board_type::kMicro, QFont::DemiBold);

    auto *linkButtons = new QWidget(m_linkBlock);
    auto *linkLayout = new QHBoxLayout(linkButtons);
    linkLayout->setContentsMargins(0, 0, 0, 0);
    linkLayout->setSpacing(4);
    for (const bool bidirectional : {false, true}) {
        auto *button = new QPushButton(boardLinkDirectionLabel(bidirectional), linkButtons);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(28);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 8px; }"
                           "QPushButton:hover { background:%4; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextSecondary).name(),
                     Theme::color(ThemeColor::BorderColor).name(),
                     Theme::color(ThemeColor::HoverColor).name()));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
        button->setToolTip(bidirectional
                               ? QStringLiteral("从选中的卡拉一条双向连线")
                               : QStringLiteral("从选中的卡拉一条单向连线（起点 → 终点）"));
        connect(button, &QPushButton::clicked, this, [this, bidirectional]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
                emit linkRequested(m_selection.card.id, bidirectional);
            }
        });
        linkLayout->addWidget(button, 1);
    }
    linkBlockLayout->addWidget(linkCaption);
    linkBlockLayout->addWidget(linkButtons);
    bodyLayout->addWidget(m_linkBlock);

    // 选中一条线后：文本（四个默认关系 + 自定义输入）。
    m_linkTextBlock = new QWidget(m_selectionBody);
    auto *textBlockLayout = new QVBoxLayout(m_linkTextBlock);
    textBlockLayout->setContentsMargins(0, 0, 0, 0);
    textBlockLayout->setSpacing(4);

    auto *textHeader = new QWidget(m_linkTextBlock);
    auto *textHeaderLayout = new QHBoxLayout(textHeader);
    textHeaderLayout->setContentsMargins(0, 0, 0, 0);
    textHeaderLayout->setSpacing(6);
    auto *textCaption = new QLabel(QStringLiteral("文本"), textHeader);
    textCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(textCaption, board_type::kMicro, QFont::DemiBold);
    textHeaderLayout->addWidget(textCaption);
    textHeaderLayout->addStretch(1);
    auto *visibleLabel = new QLabel(QStringLiteral("显示文本"), textHeader);
    visibleLabel->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(visibleLabel, board_type::kMicro);
    textHeaderLayout->addWidget(visibleLabel);
    m_linkTextSwitch = new MiniSwitch(textHeader);
    m_linkTextSwitch->setToolTip(QStringLiteral("关闭后只画线，不显示文本；文字内容仍保留"));
    connect(m_linkTextSwitch, &QAbstractButton::toggled, this, [this](bool checked) {
        if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
            emit linkTextVisibilityChangeRequested(m_selection.link.id, checked);
        }
    });
    textHeaderLayout->addWidget(m_linkTextSwitch);
    textBlockLayout->addWidget(textHeader);

    m_linkTextEdit = new QLineEdit(m_linkTextBlock);
    m_linkTextEdit->setPlaceholderText(QStringLiteral("自定义文本，或点下面的默认类型"));
    m_linkTextEdit->setFixedHeight(30);
    m_linkTextEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 9px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    board_type::apply(m_linkTextEdit, board_type::kControl);
    connect(m_linkTextEdit, &QLineEdit::editingFinished, this, [this]() {
        const QString id = m_linkTextEdit->property("linkId").toString();
        if (id.isEmpty()) {
            return;
        }
        emit linkTextChangeRequested(id, m_linkTextEdit->text());
    });
    textBlockLayout->addWidget(m_linkTextEdit);

    m_linkPresetRow = new QWidget(m_linkTextBlock);
    m_linkPresetLayout = new FlowLayout(m_linkPresetRow, 0, 4, 4);
    textBlockLayout->addWidget(m_linkPresetRow);
    bodyLayout->addWidget(m_linkTextBlock);
    m_linkPresets = defaultBoardLinkPresets();
    rebuildLinkPresetButtons();

    // 线条形状只对“选中的一条连线”出现：曲线 / 直线 / 手动。
    m_linkShapeBlock = new QWidget(m_selectionBody);
    auto *shapeBlockLayout = new QVBoxLayout(m_linkShapeBlock);
    shapeBlockLayout->setContentsMargins(0, 0, 0, 0);
    shapeBlockLayout->setSpacing(4);

    auto *shapeCaption = new QLabel(QStringLiteral("线条"), m_linkShapeBlock);
    shapeCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(shapeCaption, board_type::kMicro, QFont::DemiBold);

    auto *shapeButtons = new QWidget(m_linkShapeBlock);
    auto *shapeLayout = new QHBoxLayout(shapeButtons);
    shapeLayout->setContentsMargins(0, 0, 0, 0);
    shapeLayout->setSpacing(4);
    const QVector<BoardLinkShape> linkShapes = {BoardLinkShape::Curve, BoardLinkShape::Straight,
                                                BoardLinkShape::Manual};
    for (const BoardLinkShape shape : linkShapes) {
        auto *button = new QPushButton(boardLinkShapeLabel(shape), shapeButtons);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(28);
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 8px; }"
                           "QPushButton:hover { background:%4; }"
                           "QPushButton:checked { background:%5; border-color:%5; color:#FFFFFF; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextSecondary).name(),
                     Theme::color(ThemeColor::BorderColor).name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::AccentColor).name()));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
        switch (shape) {
        case BoardLinkShape::Curve:
            button->setToolTip(QStringLiteral("自动贴合两端的曲线"));
            break;
        case BoardLinkShape::Straight:
            button->setToolTip(QStringLiteral("两个锚点直连"));
            break;
        case BoardLinkShape::Manual:
            button->setToolTip(QStringLiteral("选中后拖动线身改变弧度"));
            break;
        }
        connect(button, &QPushButton::clicked, this, [this, shape]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
                emit linkShapeChangeRequested(m_selection.link.id, shape);
            }
        });
        m_linkShapeButtons.append(button);
        shapeLayout->addWidget(button, 1);
    }
    shapeBlockLayout->addWidget(shapeCaption);
    shapeBlockLayout->addWidget(shapeButtons);
    bodyLayout->addWidget(m_linkShapeBlock);

    // 方向：单向（起点 → 终点）/ 双向（两端箭头）。
    m_linkDirectionBlock = new QWidget(m_selectionBody);
    auto *directionBlockLayout = new QVBoxLayout(m_linkDirectionBlock);
    directionBlockLayout->setContentsMargins(0, 0, 0, 0);
    directionBlockLayout->setSpacing(4);

    auto *directionCaption = new QLabel(QStringLiteral("方向"), m_linkDirectionBlock);
    directionCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(directionCaption, board_type::kMicro, QFont::DemiBold);

    auto *directionButtons = new QWidget(m_linkDirectionBlock);
    auto *directionLayout = new QHBoxLayout(directionButtons);
    directionLayout->setContentsMargins(0, 0, 0, 0);
    directionLayout->setSpacing(4);
    for (const bool bidirectional : {false, true}) {
        auto *button = new QPushButton(boardLinkDirectionLabel(bidirectional), directionButtons);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(28);
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 8px; }"
                           "QPushButton:hover { background:%4; }"
                           "QPushButton:checked { background:%5; border-color:%5; color:#FFFFFF; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextSecondary).name(),
                     Theme::color(ThemeColor::BorderColor).name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::AccentColor).name()));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
        button->setToolTip(bidirectional ? QStringLiteral("两端都有箭头")
                                         : QStringLiteral("只有终点有箭头"));
        connect(button, &QPushButton::clicked, this, [this, bidirectional]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
                emit linkDirectionChangeRequested(m_selection.link.id, bidirectional);
            }
        });
        m_linkDirectionButtons.append(button);
        directionLayout->addWidget(button, 1);
    }
    directionBlockLayout->addWidget(directionCaption);
    directionBlockLayout->addWidget(directionButtons);
    bodyLayout->addWidget(m_linkDirectionBlock);

    // 颜色：六个预设 + 自定义取色器。
    m_linkColorBlock = new QWidget(m_selectionBody);
    auto *linkColorLayout = new QVBoxLayout(m_linkColorBlock);
    linkColorLayout->setContentsMargins(0, 0, 0, 0);
    linkColorLayout->setSpacing(4);

    auto *linkColorCaption = new QLabel(QStringLiteral("颜色"), m_linkColorBlock);
    linkColorCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(linkColorCaption, board_type::kMicro, QFont::DemiBold);
    linkColorLayout->addWidget(linkColorCaption);

    auto *linkSwatchRow = new QWidget(m_linkColorBlock);
    auto *linkSwatchLayout = new QHBoxLayout(linkSwatchRow);
    linkSwatchLayout->setContentsMargins(0, 0, 0, 0);
    linkSwatchLayout->setSpacing(4);
    const QVector<QColor> linkPresets = {
        boardLinkKindColor(BoardLinkKind::Supports), boardLinkKindColor(BoardLinkKind::Refutes),
        boardLinkKindColor(BoardLinkKind::Causes), boardLinkKindColor(BoardLinkKind::Related),
        QColor(0x3B, 0x82, 0xF6), // 蓝
        QColor(0x7C, 0x3A, 0xED), // 紫
    };
    for (const QColor &color : linkPresets) {
        auto *swatch = new FrameColorSwatch(color, linkSwatchRow);
        connect(swatch, &QAbstractButton::clicked, this, [this, color]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
                emit linkColorChangeRequested(m_selection.link.id, color);
            }
        });
        m_linkColorSwatches.append(swatch);
        linkSwatchLayout->addWidget(swatch);
    }
    linkSwatchLayout->addStretch(1);

    m_linkCustomColor = new QPushButton(QStringLiteral("自定义…"), linkSwatchRow);
    m_linkCustomColor->setCursor(Qt::PointingHandCursor);
    m_linkCustomColor->setFixedHeight(24);
    m_linkCustomColor->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 7px; }"
                       "QPushButton:hover { background:%4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(m_linkCustomColor, board_type::kLabel, QFont::Medium);
    connect(m_linkCustomColor, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
            emit linkColorPickRequested(m_selection.link.id);
        }
    });
    linkSwatchLayout->addWidget(m_linkCustomColor);
    linkColorLayout->addWidget(linkSwatchRow);
    bodyLayout->addWidget(m_linkColorBlock);

    // 粗细：四档就够，且每次点击是一条独立的撤销步。
    m_linkWidthBlock = new QWidget(m_selectionBody);
    auto *widthBlockLayout = new QVBoxLayout(m_linkWidthBlock);
    widthBlockLayout->setContentsMargins(0, 0, 0, 0);
    widthBlockLayout->setSpacing(4);

    auto *widthCaption = new QLabel(QStringLiteral("粗细"), m_linkWidthBlock);
    widthCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(widthCaption, board_type::kMicro, QFont::DemiBold);

    auto *widthButtons = new QWidget(m_linkWidthBlock);
    auto *widthLayout = new QHBoxLayout(widthButtons);
    widthLayout->setContentsMargins(0, 0, 0, 0);
    widthLayout->setSpacing(4);
    const QVector<QPair<QString, qreal>> linkWidths = {
        {QStringLiteral("细"), 1.2},
        {QStringLiteral("标准"), kBoardLinkDefaultWidth},
        {QStringLiteral("粗"), 3.6},
        {QStringLiteral("特粗"), 5.0},
    };
    for (const auto &entry : linkWidths) {
        auto *button = new QPushButton(entry.first, widthButtons);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(28);
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 4px; }"
                           "QPushButton:hover { background:%4; }"
                           "QPushButton:checked { background:%5; border-color:%5; color:#FFFFFF; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextSecondary).name(),
                     Theme::color(ThemeColor::BorderColor).name(),
                     Theme::color(ThemeColor::HoverColor).name(),
                     Theme::color(ThemeColor::AccentColor).name()));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
        button->setToolTip(QStringLiteral("线宽 %1 px").arg(entry.second, 0, 'f', 1));
        connect(button, &QPushButton::clicked, this, [this, width = entry.second]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
                emit linkWidthChangeRequested(m_selection.link.id, width);
            }
        });
        m_linkWidthButtons.append(button);
        m_linkWidthValues.append(entry.second);
        widthLayout->addWidget(button, 1);
    }
    widthBlockLayout->addWidget(widthCaption);
    widthBlockLayout->addWidget(widthButtons);

    auto *fineWidthRow = new QWidget(m_linkWidthBlock);
    auto *fineWidthLayout = new QHBoxLayout(fineWidthRow);
    fineWidthLayout->setContentsMargins(0, 0, 0, 0);
    fineWidthLayout->setSpacing(8);
    m_linkWidthSlider = new QSlider(Qt::Horizontal, fineWidthRow);
    m_linkWidthSlider->setRange(int(kBoardLinkMinWidth * 10.0),
                                int(kBoardLinkMaxWidth * 10.0));
    m_linkWidthSlider->setSingleStep(2);
    m_linkWidthSlider->setPageStep(10);
    m_linkWidthSlider->setFixedHeight(24);
    m_linkWidthSlider->setStyleSheet(
        QStringLiteral("QSlider { background:transparent; }"
                       "QSlider::groove:horizontal { height:4px; background:%1;"
                       " border-radius:2px; }"
                       "QSlider::sub-page:horizontal { background:%2; border-radius:2px; }"
                       "QSlider::handle:horizontal { width:14px; margin:-5px 0;"
                       " border-radius:7px; background:%3; border:1px solid %2; }")
            .arg(Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::AccentColor).name(),
                 Theme::color(ThemeColor::CardBackground).name()));
    m_linkWidthSlider->setToolTip(QStringLiteral("拖动调整线宽（1–8 px）"));

    m_linkWidthSpin = new QDoubleSpinBox(fineWidthRow);
    m_linkWidthSpin->setRange(kBoardLinkMinWidth, kBoardLinkMaxWidth);
    m_linkWidthSpin->setDecimals(1);
    m_linkWidthSpin->setSingleStep(0.2);
    m_linkWidthSpin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_linkWidthSpin->setAlignment(Qt::AlignRight);
    m_linkWidthSpin->setFixedSize(52, 28);
    m_linkWidthSpin->setStyleSheet(
        QStringLiteral("QDoubleSpinBox { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 6px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    board_type::apply(m_linkWidthSpin, board_type::kLabel);

    connect(m_linkWidthSlider, &QSlider::valueChanged, this, [this](int value) {
        const qreal width = value / 10.0;
        if (m_linkWidthSpin != nullptr) {
            const QSignalBlocker blocker(m_linkWidthSpin);
            m_linkWidthSpin->setValue(width);
        }
        if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
            emit linkWidthPreviewRequested(m_selection.link.id, width);
        }
    });
    connect(m_linkWidthSlider, &QSlider::sliderReleased, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
            emit linkWidthEditFinished(m_selection.link.id);
        }
    });
    connect(m_linkWidthSpin, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_linkWidthSlider != nullptr) {
            const QSignalBlocker blocker(m_linkWidthSlider);
            m_linkWidthSlider->setValue(qRound(value * 10.0));
        }
        if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
            emit linkWidthChangeRequested(m_selection.link.id, value);
        }
    });

    fineWidthLayout->addWidget(m_linkWidthSlider, 1);
    fineWidthLayout->addWidget(m_linkWidthSpin, 0);
    auto *widthUnit = new QLabel(QStringLiteral("px"), fineWidthRow);
    widthUnit->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(widthUnit, board_type::kLabel);
    fineWidthLayout->addWidget(widthUnit, 0);
    widthBlockLayout->addWidget(fineWidthRow);
    bodyLayout->addWidget(m_linkWidthBlock);

    auto *divider = new QFrame(m_selectionBody);
    divider->setObjectName(QStringLiteral("boardPanelDivider"));
    divider->setFixedHeight(1);
    divider->setStyleSheet(
        QStringLiteral("QFrame#boardPanelDivider { background:%1; border:none; }")
            .arg(Theme::color(ThemeColor::BorderColor).name()));
    bodyLayout->addWidget(divider);

    // 主操作实心、次操作描边：两个等宽，不再让“存为决策”比旁边长一截。
    const auto actionButton = [this](const QString &text, bool primary) {
        auto *button = new QPushButton(text, m_selectionBody);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(30);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        const QColor background = primary ? Theme::color(ThemeColor::AccentColor)
                                          : Theme::color(ThemeColor::CardBackground);
        const QColor foreground = primary ? QColor(Qt::white)
                                          : Theme::color(ThemeColor::TextSecondary);
        const QColor hover = primary ? Theme::color(ThemeColor::AccentColorHover)
                                     : Theme::color(ThemeColor::HoverColor);
        const QColor border = primary ? background
                                      : Theme::color(ThemeColor::BorderColor);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 8px; }"
                           "QPushButton:hover { background:%4; }"
                           "QPushButton:disabled { color:%5; }")
                .arg(background.name(), foreground.name(), border.name(), hover.name(),
                     board_type::mutedInk().name()));
        board_type::apply(button, board_type::kControl, QFont::Medium);
        return button;
    };

    auto *writeRow = new QHBoxLayout;
    writeRow->setContentsMargins(0, 0, 0, 0);
    writeRow->setSpacing(6);
    m_writeBackButton = actionButton(QStringLiteral("写回"), true);
    m_processButton = actionButton(QStringLiteral("插入过程分析"), false);
    connect(m_writeBackButton, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind != BoardInspectorSelection::Kind::Card) {
            return;
        }
        if (m_selection.card.role == BoardCardRole::Conclusion) {
            emit writeBackRequested(m_selection.card.id, BoardWriteBackKind::Decision);
        } else if (m_selection.card.role == BoardCardRole::Action) {
            emit writeBackRequested(m_selection.card.id, BoardWriteBackKind::SubGoal);
        }
    });
    connect(m_processButton, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit writeBackRequested(m_selection.card.id, BoardWriteBackKind::ProcessAnalysis);
        }
    });
    writeRow->addWidget(m_writeBackButton, 1);
    writeRow->addWidget(m_processButton, 1);
    bodyLayout->addLayout(writeRow);

    // 底行：查看类动作不铺底色，删除单独放右边并染红。
    const auto ghostButton = [this](const QString &text, const QColor &ink) {
        auto *button = new QPushButton(text, m_selectionBody);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(26);
        button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                           " border-radius:6px; padding:0 7px; }"
                           "QPushButton:hover { background:%2; }")
                .arg(ink.name(), Theme::color(ThemeColor::HoverColor).name()));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
        return button;
    };
    auto *actionRow = new QHBoxLayout;
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->setSpacing(2);
    m_openWriteBackButton = ghostButton(QStringLiteral("打开已写入"), board_type::mutedInk());
    m_openSourceButton = ghostButton(QStringLiteral("打开来源"), board_type::mutedInk());
    m_deleteButton = ghostButton(QStringLiteral("删除"), Theme::color(ThemeColor::StatusRed));
    const QColor deleteInk = Theme::color(ThemeColor::StatusRed);
    m_deleteButton->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:6px; padding:0 7px; }"
                       "QPushButton:hover { background:rgba(%2,%3,%4,22); }")
            .arg(deleteInk.name())
            .arg(deleteInk.red())
            .arg(deleteInk.green())
            .arg(deleteInk.blue()));
    connect(m_openWriteBackButton, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit openWriteBackRequested(m_selection.card.id);
        }
    });
    connect(m_openSourceButton, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Card) {
            emit openSourceRequested(m_selection.card.id);
        }
    });
    connect(m_deleteButton, &QPushButton::clicked, this, &BoardInspector::deleteRequested);
    actionRow->addWidget(m_openWriteBackButton);
    actionRow->addWidget(m_openSourceButton);
    actionRow->addStretch(1);
    actionRow->addWidget(m_deleteButton);
    bodyLayout->addLayout(actionRow);
    layout->addWidget(m_selectionPanel);

    // 选中区域时用这一块替换卡片工具：标题能直接改，不必去画布上找右键落点。
    m_framePanel = new QFrame(this);
    m_framePanel->setObjectName(QStringLiteral("boardFramePanel"));
    m_framePanel->setStyleSheet(
        QStringLiteral("QFrame#boardFramePanel { background:%1; border:1px solid %2;"
                       " border-radius:12px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    auto *framePanelLayout = new QVBoxLayout(m_framePanel);
    framePanelLayout->setContentsMargins(12, 10, 12, 12);
    framePanelLayout->setSpacing(8);

    auto *frameTitleRow = new InspectorPanelTitleRow(m_framePanel);
    m_frameTitleRow = frameTitleRow;
    frameTitleRow->clicked = [this]() { toggleEditPanel(QStringLiteral("frame")); };
    auto *frameTitleLayout = new QHBoxLayout(frameTitleRow);
    frameTitleLayout->setContentsMargins(0, 0, 0, 0);
    frameTitleLayout->setSpacing(6);
    m_frameTitle = new QLabel(QStringLiteral("区域"), frameTitleRow);
    m_frameTitle->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_frameTitle->setStyleSheet(QStringLiteral("color:%1;")
                                    .arg(Theme::color(ThemeColor::TextPrimary).name()));
    board_type::apply(m_frameTitle, board_type::kControl, QFont::DemiBold);
    m_frameCollapse = new QPushButton(QStringLiteral("▾"), frameTitleRow);
    m_frameCollapse->setCursor(Qt::PointingHandCursor);
    m_frameCollapse->setFixedSize(20, 20);
    m_frameCollapse->setFocusPolicy(Qt::NoFocus);
    m_frameCollapse->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_frameCollapse->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:5px; padding:0; }"
                       "QPushButton:hover { background:%2; }")
            .arg(board_type::mutedInk().name(), Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(m_frameCollapse, board_type::kLabel, QFont::DemiBold);
    frameTitleLayout->addWidget(m_frameTitle);
    frameTitleLayout->addStretch(1);
    frameTitleLayout->addWidget(m_frameCollapse);
    framePanelLayout->addWidget(frameTitleRow);

    m_frameBody = new QWidget(m_framePanel);
    auto *frameBodyLayout = new QVBoxLayout(m_frameBody);
    frameBodyLayout->setContentsMargins(0, 0, 0, 0);
    frameBodyLayout->setSpacing(9);
    framePanelLayout->addWidget(m_frameBody);

    m_frameSummary = new QLabel(m_frameBody);
    m_frameSummary->setWordWrap(true);
    m_frameSummary->setStyleSheet(QStringLiteral("color:%1;")
                                      .arg(Theme::color(ThemeColor::TextSecondary).name()));
    board_type::apply(m_frameSummary, board_type::kLabel);
    frameBodyLayout->addWidget(m_frameSummary);

    m_frameTitleEdit = new QLineEdit(m_frameBody);
    m_frameTitleEdit->setPlaceholderText(QStringLiteral("区域标题"));
    m_frameTitleEdit->setFixedHeight(30);
    m_frameTitleEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 9px; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    board_type::apply(m_frameTitleEdit, board_type::kControl);
    connect(m_frameTitleEdit, &QLineEdit::editingFinished, this, [this]() {
        const QString id = m_frameTitleEdit->property("frameId").toString();
        if (id.isEmpty() || m_selection.kind != BoardInspectorSelection::Kind::Frame) {
            return;
        }
        const QString title = m_frameTitleEdit->text();
        // 等这一拍结束再交给窗口：失焦常常是“点了另一张卡/区域”，
        // 在鼠标事件还没走完时重建场景会把那次点击吞掉。
        QTimer::singleShot(0, this,
                           [this, id, title]() { emit frameTitleChangeRequested(id, title); });
    });
    frameBodyLayout->addWidget(m_frameTitleEdit);

    m_frameColorRow = new QWidget(m_frameBody);
    auto *colorLayout = new QVBoxLayout(m_frameColorRow);
    colorLayout->setContentsMargins(0, 0, 0, 0);
    colorLayout->setSpacing(4);

    auto *colorCaption = new QLabel(QStringLiteral("颜色"), m_frameColorRow);
    colorCaption->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(colorCaption, board_type::kMicro, QFont::DemiBold);
    colorLayout->addWidget(colorCaption);

    auto *swatchRow = new QWidget(m_frameColorRow);
    auto *swatchLayout = new QHBoxLayout(swatchRow);
    swatchLayout->setContentsMargins(0, 0, 0, 0);
    swatchLayout->setSpacing(4);
    const QVector<QColor> presets = {
        boardFrameToneColor(BoardFrameTone::Blue),
        boardFrameToneColor(BoardFrameTone::Green),
        boardFrameToneColor(BoardFrameTone::Orange),
        boardFrameToneColor(BoardFrameTone::Purple),
        QColor(0xEF, 0x44, 0x44), // 红
        QColor(0x6B, 0x72, 0x80), // 灰
    };
    for (const QColor &color : presets) {
        auto *swatch = new FrameColorSwatch(color, swatchRow);
        connect(swatch, &QAbstractButton::clicked, this, [this, color]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Frame) {
                emit frameColorChangeRequested(m_selection.frame.id, color);
            }
        });
        m_frameSwatches.append(swatch);
        swatchLayout->addWidget(swatch);
    }
    swatchLayout->addStretch(1);

    m_frameCustomColor = new QPushButton(QStringLiteral("自定义…"), swatchRow);
    m_frameCustomColor->setCursor(Qt::PointingHandCursor);
    m_frameCustomColor->setFixedHeight(24);
    m_frameCustomColor->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 7px; }"
                       "QPushButton:hover { background:%4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(m_frameCustomColor, board_type::kLabel, QFont::Medium);
    connect(m_frameCustomColor, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Frame) {
            emit frameColorPickRequested(m_selection.frame.id);
        }
    });
    swatchLayout->addWidget(m_frameCustomColor);

    colorLayout->addWidget(swatchRow);
    frameBodyLayout->addWidget(m_frameColorRow);

    auto *frameButtonRow = new QHBoxLayout;
    frameButtonRow->setContentsMargins(0, 0, 0, 0);
    frameButtonRow->setSpacing(6);
    auto *frameResize = new QPushButton(QStringLiteral("设置大小…"), m_frameBody);
    frameResize->setCursor(Qt::PointingHandCursor);
    frameResize->setFixedHeight(30);
    frameResize->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0 8px; }"
                       "QPushButton:hover { background:%4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(frameResize, board_type::kControl, QFont::Medium);

    auto *frameDelete = new QPushButton(QStringLiteral("删除区域"), m_frameBody);
    frameDelete->setCursor(Qt::PointingHandCursor);
    frameDelete->setFixedHeight(30);
    const QColor frameDeleteInk = Theme::color(ThemeColor::StatusRed);
    frameDelete->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:8px; padding:0 8px; }"
                       "QPushButton:hover { background:rgba(%2,%3,%4,22); }")
            .arg(frameDeleteInk.name())
            .arg(frameDeleteInk.red())
            .arg(frameDeleteInk.green())
            .arg(frameDeleteInk.blue()));
    board_type::apply(frameDelete, board_type::kControl, QFont::Medium);
    connect(frameResize, &QPushButton::clicked, this, [this]() {
        if (m_selection.kind == BoardInspectorSelection::Kind::Frame) {
            emit frameResizeRequested(m_selection.frame.id);
        }
    });
    connect(frameDelete, &QPushButton::clicked, this, &BoardInspector::deleteRequested);
    frameButtonRow->addWidget(frameResize, 1);
    frameButtonRow->addWidget(frameDelete, 1);
    frameBodyLayout->addLayout(frameButtonRow);
    layout->addWidget(m_framePanel);
    m_framePanel->setVisible(false);

    m_visibleCount = new QLabel(this);
    m_visibleCount->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(m_visibleCount, board_type::kLabel);
    layout->addWidget(m_visibleCount);

    m_scroll = new QScrollArea(this);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    // 与目标页/统计页/时间线同一根 ThinScrollBar：滑块常态 6px、悬停 10px。
    m_scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    m_scroll->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, m_scroll));
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setStyleSheet(
        QStringLiteral("QScrollArea { background:transparent; border:none; }"
                       "QScrollArea > QWidget > QWidget { background:transparent; }"));
    m_list = new QWidget(m_scroll);
    m_listLayout = new QVBoxLayout(m_list);
    m_listLayout->setContentsMargins(0, 0, 0, 0);
    m_listLayout->setSpacing(6);
    m_scroll->setWidget(m_list);
    layout->addWidget(m_scroll, 1);

    // 默认全部收起：五个类型标题一屏能看全，展开哪一个由用户决定。
    for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                     BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                     BoardCardRole::Action}) {
        m_collapsedGroups.insert(static_cast<int>(role));
    }
}

bool BoardInspector::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_cardTextEdit && event->type() == QEvent::FocusOut) {
        const QString id = m_cardTextEdit->property("cardId").toString();
        if (!id.isEmpty()) {
            emit cardTextChangeRequested(id, m_cardTextEdit->toPlainText());
        }
    }
    return QFrame::eventFilter(watched, event);
}

void BoardInspector::setSelection(const BoardInspectorSelection &selection)
{
    const bool samePanel = m_selection.samePanel(selection);
    m_selection = selection;
    if (samePanel) {
        return;
    }
    applySelection();
}

void BoardInspector::setLinkPresets(const QVector<BoardLinkPreset> &presets)
{
    if (m_linkPresets == presets) {
        refreshPresetChecks();
        return;
    }
    m_linkPresets = presets;
    rebuildLinkPresetButtons();
    refreshPresetChecks();
}

void BoardInspector::rebuildLinkPresetButtons()
{
    if (m_linkPresetRow == nullptr) {
        return;
    }
    if (QLayout *oldLayout = m_linkPresetRow->layout()) {
        while (QLayoutItem *item = oldLayout->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                widget->hide();
                widget->setParent(nullptr);
                widget->deleteLater();
            }
            delete item;
        }
        delete oldLayout;
    }
    m_linkTextPresetButtons.clear();
    m_linkTextPresetIds.clear();
    m_linkPresetLayout = new FlowLayout(m_linkPresetRow, 0, 4, 4);

    const QFontMetrics metrics(board_type::font(board_type::kLabel, QFont::Medium));
    for (const BoardLinkPreset &preset : m_linkPresets) {
        auto *button = new QPushButton(m_linkPresetRow);
        const QString label = preset.text.isEmpty() ? QStringLiteral("无文本") : preset.text;
        const QString shown = metrics.elidedText(label, Qt::ElideRight, 96);
        button->setText(shown);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(26);
        button->setCheckable(true);
        button->setAutoExclusive(true);
        const QColor ink = preset.color.isEmpty() ? boardLinkKindColor(preset.kind)
                                                  : QColor(preset.color);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                           " border-radius:8px; padding:0 7px; }"
                           "QPushButton:hover { background:rgba(%4,%5,%6,22); color:%7;"
                           " border-color:rgba(%4,%5,%6,130); }"
                           "QPushButton:checked { background:rgba(%4,%5,%6,32); color:%7;"
                           " border-color:%7; }")
                .arg(Theme::color(ThemeColor::CardBackground).name(),
                     Theme::color(ThemeColor::TextSecondary).name(),
                     Theme::color(ThemeColor::BorderColor).name())
                .arg(ink.red())
                .arg(ink.green())
                .arg(ink.blue())
                .arg(ink.name()));
        button->setIcon(relationDot(ink));
        button->setIconSize(QSize(8, 8));
        board_type::apply(button, board_type::kLabel, QFont::Medium);
        button->setToolTip(QStringLiteral("%1\n颜色 %2 · 线宽 %3 px · %4\n右键：重命名 / 用当前线条更新属性 / 恢复默认设置 / 删除")
                               .arg(label, ink.name(QColor::HexRgb).toUpper(),
                                    QString::number(preset.width, 'f', 1),
                                    boardLinkShapeLabel(preset.shape)));
        connect(button, &QPushButton::clicked, this, [this, id = preset.id]() {
            if (m_selection.kind == BoardInspectorSelection::Kind::Link) {
                emit linkPresetApplyRequested(m_selection.link.id, id);
            }
        });
        button->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(button, &QWidget::customContextMenuRequested, this,
                [this, id = preset.id, button](const QPoint &pos) {
                    emit linkPresetContextMenuRequested(id, button->mapToGlobal(pos));
                });
        m_linkTextPresetButtons.append(button);
        m_linkTextPresetIds.append(preset.id);
        m_linkPresetLayout->addWidget(button);
    }

    // 「＋」跟着最后一个标签后面，而不是单独浮在右边。
    auto *addButton = new QPushButton(QStringLiteral("＋"), m_linkPresetRow);
    addButton->setCursor(Qt::PointingHandCursor);
    addButton->setFixedSize(30, 26);
    addButton->setToolTip(QStringLiteral("添加线条标签（使用当前线条的颜色 / 线型 / 粗细）"));
    addButton->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:8px; padding:0; }"
                       "QPushButton:hover { background:%4; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::TextSecondary).name(),
                 Theme::color(ThemeColor::BorderColor).name(),
                 Theme::color(ThemeColor::HoverColor).name()));
    board_type::apply(addButton, board_type::kLabel, QFont::DemiBold);
    connect(addButton, &QPushButton::clicked, this, &BoardInspector::linkPresetAddRequested);
    m_linkPresetLayout->addWidget(addButton);
    m_linkPresetRow->updateGeometry();
}

void BoardInspector::refreshPresetChecks()
{
    const bool linkSelected = m_selection.kind == BoardInspectorSelection::Kind::Link;
    for (int i = 0; i < m_linkTextPresetButtons.size() && i < m_linkPresets.size(); ++i) {
        bool match = false;
        if (linkSelected) {
            const BoardLink &link = m_selection.link;
            const BoardLinkPreset &preset = m_linkPresets.at(i);
            if (!link.presetId.isEmpty()) {
                // 有明确“最近应用的标签”时只认它：后续改颜色/线型/粗细仍算这个标签。
                match = preset.id == link.presetId;
            } else {
                const QString linkColor = link.color.isEmpty()
                    ? boardLinkKindColorHex(link.kind)
                    : link.color;
                match = boardLinkText(link) == preset.text
                    && link.showText == preset.showText
                    && qAbs(link.width - preset.width) < 0.05
                    && link.shape == preset.shape
                    && linkColor.compare(preset.color, Qt::CaseInsensitive) == 0;
            }
        }
        m_linkTextPresetButtons.at(i)->setChecked(match);
    }
}

void BoardInspector::focusLinkText()
{
    if (m_selection.kind != BoardInspectorSelection::Kind::Link || m_linkTextEdit == nullptr) {
        return;
    }
    m_linkTextEdit->setFocus(Qt::OtherFocusReason);
    m_linkTextEdit->selectAll();
}

void BoardInspector::updateSelectedFrameRect(const QRectF &rect)
{
    if (m_selection.kind != BoardInspectorSelection::Kind::Frame
        || m_selection.frame.rect == rect || m_frameSummary == nullptr) {
        return;
    }
    m_selection.frame.rect = rect;
    m_frameSummary->setText(frameSummaryText(m_selection.frame));
}

QString BoardInspector::selectionEditKey() const
{
    switch (m_selection.kind) {
    case BoardInspectorSelection::Kind::Card: return QStringLiteral("card");
    case BoardInspectorSelection::Kind::Link: return QStringLiteral("link");
    case BoardInspectorSelection::Kind::Mixed: return QStringLiteral("mixed");
    case BoardInspectorSelection::Kind::Frame: return QStringLiteral("frame");
    case BoardInspectorSelection::Kind::None: break;
    }
    return QStringLiteral("none");
}

void BoardInspector::toggleEditPanel(const QString &key)
{
    if (m_collapsedEditPanels.contains(key)) {
        m_collapsedEditPanels.remove(key);
    } else {
        m_collapsedEditPanels.insert(key);
    }
    applySelection();
}

void BoardInspector::applySelection()
{
    const auto &selection = m_selection;
    const QString editKey = selectionEditKey();
    QString editTitle = QStringLiteral("编辑");
    switch (selection.kind) {
    case BoardInspectorSelection::Kind::Card:
        editTitle = QStringLiteral("卡片");
        break;
    case BoardInspectorSelection::Kind::Link:
        editTitle = QStringLiteral("连线");
        break;
    case BoardInspectorSelection::Kind::Mixed:
        editTitle = QStringLiteral("多选");
        break;
    case BoardInspectorSelection::Kind::Frame:
        editTitle = QStringLiteral("区域");
        break;
    case BoardInspectorSelection::Kind::None:
        break;
    }
    const bool editCollapsed = m_collapsedEditPanels.contains(editKey);
    m_selectionPanel->setVisible(selection.kind == BoardInspectorSelection::Kind::Card
                                 || selection.kind == BoardInspectorSelection::Kind::Link
                                 || selection.kind == BoardInspectorSelection::Kind::Mixed);
    m_selectionTitle->setText(editTitle);
    m_selectionBody->setVisible(!editCollapsed);
    m_selectionCollapse->setText(editCollapsed ? QStringLiteral("▸")
                                               : QStringLiteral("▾"));
    if (m_selectionTitleRow != nullptr) {
        m_selectionTitleRow->setToolTip(editCollapsed ? QStringLiteral("展开编辑区")
                                                      : QStringLiteral("收起编辑区"));
    }
    m_framePanel->setVisible(false);
    m_roleField->setVisible(false);
    m_cardTextField->setVisible(false);
    m_cardStyleBlock->setVisible(false);
    m_linkBlock->setVisible(false);
    m_linkTextBlock->setVisible(false);
    m_linkShapeBlock->setVisible(false);
    m_linkDirectionBlock->setVisible(false);
    m_linkColorBlock->setVisible(false);
    m_linkWidthBlock->setVisible(false);
    m_writeBackButton->setVisible(false);
    m_processButton->setVisible(false);
    m_openWriteBackButton->setVisible(false);
    m_openSourceButton->setVisible(false);
    m_deleteButton->setVisible(false);

    if (selection.kind == BoardInspectorSelection::Kind::Frame) {
        const BoardFrame &frame = selection.frame;
        m_framePanel->setVisible(true);
        const bool frameCollapsed = m_collapsedEditPanels.contains(QStringLiteral("frame"));
        m_frameBody->setVisible(!frameCollapsed);
        m_frameCollapse->setText(frameCollapsed ? QStringLiteral("▸")
                                                : QStringLiteral("▾"));
        if (m_frameTitleRow != nullptr) {
            m_frameTitleRow->setToolTip(frameCollapsed ? QStringLiteral("展开区域编辑")
                                                       : QStringLiteral("收起区域编辑"));
        }
        m_frameSummary->setText(frameSummaryText(frame));
        if (!m_frameTitleEdit->hasFocus()) {
            m_frameTitleEdit->setProperty("frameId", frame.id);
            m_frameTitleEdit->setText(frame.title);
        }
        refreshFrameColors();
        return;
    }
    if (selection.kind == BoardInspectorSelection::Kind::Link) {
        const BoardLink &link = selection.link;

        m_linkTextBlock->setVisible(true);
        if (!m_linkTextEdit->hasFocus()) {
            m_linkTextEdit->setProperty("linkId", link.id);
            m_linkTextEdit->setText(boardLinkVisibleText(link));
        }
        if (m_linkTextSwitch != nullptr) {
            const QSignalBlocker blocker(m_linkTextSwitch);
            m_linkTextSwitch->setChecked(link.showText);
        }
        refreshPresetChecks();

        m_linkShapeBlock->setVisible(true);
        for (int i = 0; i < m_linkShapeButtons.size(); ++i) {
            m_linkShapeButtons.at(i)->setChecked(static_cast<int>(link.shape) == i);
        }

        m_linkDirectionBlock->setVisible(true);
        for (int i = 0; i < m_linkDirectionButtons.size(); ++i) {
            m_linkDirectionButtons.at(i)->setChecked((i == 1) == link.bidirectional);
        }

        m_linkColorBlock->setVisible(true);
        refreshLinkColors();

        m_linkWidthBlock->setVisible(true);
        for (int i = 0; i < m_linkWidthButtons.size(); ++i) {
            m_linkWidthButtons.at(i)->setChecked(
                qAbs(m_linkWidthValues.value(i) - link.width) < 0.05);
        }
        if (m_linkWidthSlider != nullptr) {
            const QSignalBlocker blocker(m_linkWidthSlider);
            m_linkWidthSlider->setValue(qRound(link.width * 10.0));
        }
        if (m_linkWidthSpin != nullptr) {
            const QSignalBlocker blocker(m_linkWidthSpin);
            m_linkWidthSpin->setValue(link.width);
        }

        m_deleteButton->setVisible(true);
        return;
    }
    if (selection.kind == BoardInspectorSelection::Kind::Card) {
        const BoardCard &card = selection.card;
        if (card.kind == BoardCardKind::Note) {
            m_cardTextField->setVisible(true);
            if (!m_cardTextEdit->hasFocus()) {
                m_cardTextEdit->setProperty("cardId", card.id);
                m_cardTextEdit->setPlainText(card.text);
            }
            m_cardStyleBlock->setVisible(true);
            refreshCardTextStyles();
            m_updating = true;
            const QSignalBlocker blocker(m_roleCombo);
            m_roleCombo->setCurrentIndex(static_cast<int>(card.role));
            m_updating = false;
            m_roleField->setVisible(true);
            if (card.role == BoardCardRole::Conclusion) {
                m_writeBackButton->setText(QStringLiteral("存为决策"));
                m_writeBackButton->setVisible(true);
                m_processButton->setVisible(true);
            } else if (card.role == BoardCardRole::Action) {
                m_writeBackButton->setText(QStringLiteral("建为子目标"));
                m_writeBackButton->setVisible(true);
            } else if (card.role == BoardCardRole::Note
                       || card.role == BoardCardRole::Hypothesis) {
                m_processButton->setVisible(true);
            }
            if (card.writeBack.kind != BoardWriteBackKind::None) {
                m_openWriteBackButton->setVisible(true);
            }
        }
        m_linkBlock->setVisible(true);
        const bool attachmentCard = card.kind == BoardCardKind::Attachment;
        const bool imageCard = attachmentCard && card.sourceKind == AttachmentKind::kImage;
        QString openLabel = QStringLiteral("打开来源");
        if (imageCard) {
            openLabel = QStringLiteral("查看原图");
        } else if (attachmentCard && card.sourceKind != AttachmentKind::kVideo
                   && card.sourceKind != AttachmentKind::kVoice) {
            openLabel = QStringLiteral("打开");
        }
        m_openSourceButton->setText(openLabel);
        m_openSourceButton->setVisible(card.kind == BoardCardKind::Entry || attachmentCard);
        m_deleteButton->setVisible(true);
        return;
    }
    if (selection.kind == BoardInspectorSelection::Kind::Mixed) {
        m_deleteButton->setVisible(true);
        return;
    }
}

void BoardInspector::refreshFrameColors()
{
    if (m_frameColorRow == nullptr
        || m_selection.kind != BoardInspectorSelection::Kind::Frame) {
        return;
    }
    const QColor current = boardFrameColor(m_selection.frame);
    for (QAbstractButton *button : m_frameSwatches) {
        auto *swatch = static_cast<FrameColorSwatch *>(button);
        if (swatch != nullptr) {
            swatch->setChosen(swatch->color().rgb() == current.rgb());
        }
    }
    if (m_frameCustomColor != nullptr) {
        m_frameCustomColor->setIcon(relationDot(current));
        m_frameCustomColor->setIconSize(QSize(8, 8));
        m_frameCustomColor->setToolTip(
            QStringLiteral("当前颜色 %1；点开取色器")
                .arg(current.name(QColor::HexRgb).toUpper()));
    }
}

void BoardInspector::refreshLinkColors()
{
    if (m_linkColorBlock == nullptr
        || m_selection.kind != BoardInspectorSelection::Kind::Link) {
        return;
    }
    const QColor current = linkInk(m_selection.link);
    for (QAbstractButton *button : m_linkColorSwatches) {
        auto *swatch = static_cast<FrameColorSwatch *>(button);
        if (swatch != nullptr) {
            swatch->setChosen(swatch->color().rgb() == current.rgb());
        }
    }
    if (m_linkCustomColor != nullptr) {
        m_linkCustomColor->setIcon(relationDot(current));
        m_linkCustomColor->setIconSize(QSize(8, 8));
        m_linkCustomColor->setToolTip(
            QStringLiteral("当前颜色 %1；点开取色器")
                .arg(current.name(QColor::HexRgb).toUpper()));
    }
}

void BoardInspector::refreshCardTextStyles()
{
    if (m_cardStyleBlock == nullptr
        || m_selection.kind != BoardInspectorSelection::Kind::Card) {
        return;
    }
    const BoardCard &card = m_selection.card;
    const int size = board_card_style::textPixelSize(card);
    for (int i = 0; i < m_cardTextSizeButtons.size(); ++i) {
        const int presetSize = m_cardTextSizeValues.value(i) <= 0
            ? board_type::kBody
            : m_cardTextSizeValues.value(i);
        const QSignalBlocker blocker(m_cardTextSizeButtons.at(i));
        m_cardTextSizeButtons.at(i)->setChecked(presetSize == size);
    }

    const bool themed = card.textColor.isEmpty();
    if (m_cardTextDefaultColor != nullptr) {
        const QSignalBlocker blocker(m_cardTextDefaultColor);
        m_cardTextDefaultColor->setChecked(themed);
    }
    const QColor current = board_card_style::textInk(card);
    for (QAbstractButton *button : m_cardTextColorSwatches) {
        auto *swatch = static_cast<FrameColorSwatch *>(button);
        if (swatch != nullptr) {
            swatch->setChosen(!themed && swatch->color().rgb() == current.rgb());
        }
    }
    if (m_cardTextCustomColor != nullptr) {
        m_cardTextCustomColor->setIcon(relationDot(current));
        m_cardTextCustomColor->setIconSize(QSize(8, 8));
        m_cardTextCustomColor->setToolTip(
            QStringLiteral("当前颜色 %1；点开取色器")
                .arg(current.name(QColor::HexRgb).toUpper()));
    }

    if (m_cardTextBoldButton != nullptr) {
        const QSignalBlocker blocker(m_cardTextBoldButton);
        m_cardTextBoldButton->setChecked(card.textBold);
    }
    if (m_cardTextItalicButton != nullptr) {
        const QSignalBlocker blocker(m_cardTextItalicButton);
        m_cardTextItalicButton->setChecked(card.textItalic);
    }
    for (int i = 0; i < m_cardTextAlignButtons.size(); ++i) {
        const QSignalBlocker blocker(m_cardTextAlignButtons.at(i));
        m_cardTextAlignButtons.at(i)->setChecked(static_cast<int>(card.textAlign) == i);
    }
}

void BoardInspector::syncContent(BoardInspectorFeed &feed, int linkCount)
{
    if (!feed.initialized()) {
        return;
    }
    const bool linksChanged = linkCount != m_linkCount;
    if (m_feed == &feed && m_feedRevision == feed.revision() && !linksChanged) {
        return;
    }
    m_feed = &feed;
    m_feedRevision = feed.revision();
    m_linkCount = linkCount;
    m_counts = feed.counts();
    m_counts.links = linkCount;
    ensureGroups();
    rebuildList();
    feed.clearDirty();
    refreshVisibleCount();
}

void BoardInspector::refreshVisibleCount()
{
    if (m_visibleCount == nullptr || m_feed == nullptr) {
        return;
    }
    const BoardInspectorFilter &filter = m_feed->filter();
    if (filter.roleMask != 0 || !filter.search.trimmed().isEmpty()) {
        m_visibleCount->setText(
            QStringLiteral("显示 %1 / %2").arg(m_counts.visibleCards).arg(m_counts.totalCards));
    } else {
        m_visibleCount->setText(
            QStringLiteral("%1 张卡 · %2 条连线").arg(m_counts.totalCards).arg(m_counts.links));
    }
}

void BoardInspector::ensureGroups()
{
    if (m_listLayout == nullptr || m_empty != nullptr) {
        return;
    }
    const QVector<BoardCardRole> roles = {
        BoardCardRole::Note, BoardCardRole::Question, BoardCardRole::Hypothesis,
        BoardCardRole::Conclusion, BoardCardRole::Action};
    for (const BoardCardRole role : roles) {
        const int key = static_cast<int>(role);
        auto *header = new InspectorGroupHeader(
            role, [this, role]() { toggleGroup(static_cast<int>(role)); }, m_list);
        auto *body = new QWidget(m_list);
        body->setObjectName(QStringLiteral("inspectorGroupBody%1").arg(key));
        auto *bodyLayout = new QVBoxLayout(body);
        bodyLayout->setContentsMargins(0, 0, 0, 0);
        bodyLayout->setSpacing(6);
        header->hide();
        body->hide();
        m_listLayout->addWidget(header);
        m_listLayout->addWidget(body);
        m_groupHeaders.insert(key, header);
        m_groupBodies.insert(key, body);
    }

    m_empty = new QLabel(m_list);
    m_empty->setWordWrap(true);
    m_empty->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(m_empty, board_type::kLabel);
    m_empty->hide();
    m_listLayout->addWidget(m_empty);
    m_listLayout->addStretch(1);
}

void BoardInspector::clearGroup(int role)
{
    const int key = role;
    QWidget *body = m_groupBodies.value(key, nullptr);
    if (body == nullptr) {
        return;
    }
    auto *layout = qobject_cast<QVBoxLayout *>(body->layout());
    if (layout != nullptr) {
        while (QLayoutItem *item = layout->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                // 退役顺序沿用 RowHost：先 hide、再脱离父级、最后 deleteLater。
                widget->hide();
                widget->setParent(nullptr);
                widget->deleteLater();
            }
            delete item;
        }
    }
    m_groupRows.remove(key);
    m_groupOrder.remove(key);
    m_groupSignatures.remove(key);
}

void BoardInspector::syncGroup(int role, const QVector<BoardCard> &cards)
{
    const int key = role;
    QWidget *body = m_groupBodies.value(key, nullptr);
    if (body == nullptr) {
        return;
    }
    auto *layout = qobject_cast<QVBoxLayout *>(body->layout());
    if (layout == nullptr) {
        return;
    }

    QVector<QString> desired;
    desired.reserve(cards.size());
    for (const BoardCard &card : cards) {
        desired.append(card.id);
    }
    // 同一组的内容与顺序都没变（例如只是卡片位置/几何变了）：一行都不碰。
    QVector<QString> &order = m_groupOrder[key];
    const quint64 signature = inspectorCardsSignature(cards);
    if (m_groupSignatures.value(key) == signature && order == desired) {
        return;
    }

    // 1) 退役这一组里已经不该出现的行。
    QHash<QString, QWidget *> &rows = m_groupRows[key];
    QSet<QString> desiredSet;
    desiredSet.reserve(desired.size());
    for (const QString &id : desired) {
        desiredSet.insert(id);
    }
    for (auto it = rows.begin(); it != rows.end();) {
        if (!desiredSet.contains(it.key())) {
            QWidget *row = it.value();
            layout->removeWidget(row);
            row->hide();
            row->setParent(nullptr);
            row->deleteLater();
            it = rows.erase(it);
        } else {
            ++it;
        }
    }

    // 2) 已有的行就地更新，缺的行补建。
    const bool isOutcome = role == static_cast<int>(BoardCardRole::Conclusion)
        || role == static_cast<int>(BoardCardRole::Action);
    for (const BoardCard &card : cards) {
        const QString preview = inspectorPreview(card.text);
        const QString meta = isOutcome ? boardOutcomeStatusText(card) : QString();
        const QString tooltip = preview != card.text.simplified() ? card.text : QString();
        QWidget *existing = rows.value(card.id, nullptr);
        if (existing == nullptr) {
            auto *row = new InspectorCard(
                static_cast<BoardCardRole>(role), preview, meta,
                [this, id = card.id]() { emit cardActivated(id); }, body);
            row->setToolTip(tooltip);
            rows.insert(card.id, row);
            layout->addWidget(row);
        } else {
            static_cast<InspectorCard *>(existing)->update(
                static_cast<BoardCardRole>(role), preview, meta, tooltip);
        }
    }

    // 3) 顺序真的变了才重排；纯内容更新不动布局。
    if (order != desired) {
        for (int i = 0; i < desired.size(); ++i) {
            QWidget *row = rows.value(desired.at(i), nullptr);
            if (row != nullptr) {
                layout->insertWidget(i, row);
            }
        }
        order = desired;
    }
    m_groupSignatures.insert(key, signature);
}

void BoardInspector::rebuildGroup(int role)
{
    const int key = role;
    QWidget *headerWidget = m_groupHeaders.value(key, nullptr);
    QWidget *body = m_groupBodies.value(key, nullptr);
    if (headerWidget == nullptr || body == nullptr || m_feed == nullptr) {
        return;
    }
    const BoardCardRole cardRole = static_cast<BoardCardRole>(role);
    auto *header = static_cast<InspectorGroupHeader *>(headerWidget);
    const bool collapsed = m_collapsedGroups.contains(key);
    header->setState(m_feed->groupCount(cardRole), collapsed);
    if (collapsed) {
        // 先藏起来再退役行：旧行不会停在原坐标与新行叠在一起。
        body->hide();
        clearGroup(role);
        return;
    }
    // 只有这一组真的变了才取这一组的卡（收起/没变的组连副本都不建）。
    if (m_feed->groupDirty(cardRole) || !m_groupSignatures.contains(key)) {
        syncGroup(role, m_feed->groupCards(cardRole));
    }
    body->show();
}

void BoardInspector::toggleGroup(int role)
{
    ensureGroups();
    const int key = role;
    QWidget *headerWidget = m_groupHeaders.value(key, nullptr);
    QWidget *body = m_groupBodies.value(key, nullptr);
    if (headerWidget == nullptr || body == nullptr || headerWidget->isHidden()) {
        return;
    }
    QScrollBar *scrollBar = m_scroll != nullptr ? m_scroll->verticalScrollBar() : nullptr;
    const int scrollValue = scrollBar != nullptr ? scrollBar->value() : 0;
    const bool expanding = m_collapsedGroups.contains(key);
    const QVector<BoardCard> cards =
        m_feed != nullptr ? m_feed->groupCards(static_cast<BoardCardRole>(role)) : QVector<BoardCard>{};
    auto *header = static_cast<InspectorGroupHeader *>(headerWidget);

    // 与目标页 GoalCard 的展开/收起同一条路：冻住重绘，改可见性/挂行，把布局
    // 当场算完，再放开——不会出现“空出来的区域先刷一帧、下一帧卡片再落位”的闪。
    layout_settle::withoutIntermediateFrame(m_list, [&]() {
        if (expanding) {
            m_collapsedGroups.remove(key);
            syncGroup(role, cards);
            body->show();
            header->setState(cards.size(), false);
        } else {
            m_collapsedGroups.insert(key);
            body->hide();
            clearGroup(role);
            header->setState(cards.size(), true);
        }
    });

    if (scrollBar != nullptr) {
        scrollBar->setValue(qMin(scrollValue, scrollBar->maximum()));
    }
}

void BoardInspector::expandGroup(BoardCardRole role)
{
    ensureGroups();
    const int key = static_cast<int>(role);
    if (m_collapsedGroups.contains(key)) {
        toggleGroup(key);
    }
}

QString BoardInspector::debugButtonState(const QString &name) const
{
    const QPushButton *button = nullptr;
    if (name == QLatin1String("writeBack")) {
        button = m_writeBackButton;
    } else if (name == QLatin1String("process")) {
        button = m_processButton;
    } else if (name == QLatin1String("openWritten")) {
        button = m_openWriteBackButton;
    }
    return button != nullptr && button->isVisible() ? button->text() : QStringLiteral("-");
}

int BoardInspector::visibleRowCount() const
{
    int count = 0;
    for (auto it = m_groupBodies.constBegin(); it != m_groupBodies.constEnd(); ++it) {
        QWidget *body = it.value();
        if (body == nullptr || !body->isVisible()) {
            continue;
        }
        auto *layout = qobject_cast<QVBoxLayout *>(body->layout());
        if (layout != nullptr) {
            count += layout->count();
        }
    }
    return count;
}

void BoardInspector::debugResetStats()
{
    if (m_feed != nullptr) {
        m_feed->debugResetStats();
    }
}

BoardInspector::DebugStats BoardInspector::debugStats() const
{
    if (m_feed == nullptr) {
        return DebugStats{};
    }
    const BoardInspectorFeed::DebugStats stats = m_feed->debugStats();
    return DebugStats{stats.scanCards, stats.cardsCopied, stats.contentBuilds};
}

void BoardInspector::rebuildList()
{
    if (m_listLayout == nullptr || m_feed == nullptr) {
        return;
    }
    ensureGroups();
    QScrollBar *scrollBar = m_scroll != nullptr ? m_scroll->verticalScrollBar() : nullptr;
    const int scrollValue = scrollBar != nullptr ? scrollBar->value() : 0;
    const BoardInspectorFilter &filter = m_feed->filter();

    // 类型筛选打开时只留选中的组；「全部」时五个类型标题都显示，空组也留标题和 0。
    QVector<BoardCardRole> roles;
    if (filter.roleMask != 0) {
        for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                         BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                         BoardCardRole::Action}) {
            if ((filter.roleMask & boardRoleBit(role)) != 0) {
                roles.append(role);
            }
        }
    } else {
        roles = {BoardCardRole::Note, BoardCardRole::Question, BoardCardRole::Hypothesis,
                 BoardCardRole::Conclusion, BoardCardRole::Action};
    }

    for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                     BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                     BoardCardRole::Action}) {
        const int key = static_cast<int>(role);
        QWidget *header = m_groupHeaders.value(key, nullptr);
        if (header == nullptr) {
            continue;
        }
        if (!roles.contains(role)) {
            header->hide();
            if (QWidget *body = m_groupBodies.value(key, nullptr)) {
                body->hide();
            }
            clearGroup(key);
            continue;
        }
        header->show();
        rebuildGroup(key);
    }

    // 命中的便签数由 feed 直接给（分组时已经算过），不再为计数再扫一遍卡表。
    const int cardCount = m_feed->noteCount();
    if (cardCount == 0) {
        QString hint;
        const QString search = filter.search.trimmed();
        if (!search.isEmpty()) {
            hint = QStringLiteral("没有匹配「%1」的便签。").arg(search);
        } else if (filter.roleMask != 0) {
            hint = filter.roleMask == kAllBoardRolesMask
                ? QStringLiteral("还没有便签；双击画布空白新建一张，或从左侧拖入来源。")
                : QStringLiteral("没有「%1」类型的便签；把便签的类型改成它就会出现在这里。")
                      .arg(boardRoleFilterLabel(filter.roleMask));
        } else {
            hint = QStringLiteral("还没有便签；双击画布空白新建一张，或从左侧拖入来源。");
        }
        m_empty->setText(hint);
        m_empty->show();
    } else {
        m_empty->hide();
    }

    // 收/展或改字后都尽量停在原来的滚动位置；内容变短时由滚动条自己夹到最大值。
    if (scrollBar != nullptr && scrollValue > 0) {
        QTimer::singleShot(0, this, [this, scrollValue]() {
            if (m_scroll != nullptr) {
                m_scroll->verticalScrollBar()->setValue(scrollValue);
            }
        });
    }
}

} // namespace jiwei
