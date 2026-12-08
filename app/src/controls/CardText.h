// 时间线条目**正文**在卡片上的呈现（票 01 之前就有了，形态在这一版收成一个控件）。
//
// 为什么要自己画、而不是一个 `QLabel(setWordWrap(true))`（两条都是实测出来的）：
//
//   1. **换行方式**：`QLabel` 的换行是"词边界"（`QTextOption::WordWrap`），一个超长的英文词
//      （`averylongsingleword…`）**整段不换行**，直接跑出卡片右边；中文虽然会断，但同一个控件
//      两种表现。这里与两个输入框用的是**同一条**口径：`WrapAtWordBoundaryOrAnywhere`。
//   2. **它会把整列撑宽**：开着换行的 `QLabel` 仍按"整段文字一行排开"报 `sizeHint()`，上游布局
//      照它分配 → 整列被撑到 2000+ px（实测 `listContainer=2151`、卡片 2124 宽），而横向滚动是关的，
//      于是"文字既不换行、又跑出屏幕"。这一层自己实现 `sizeHint()`：宽度不诉求、高度按当前宽度算。
//
// 另外两个形态（用户点名）：**卡片正文最多 4 行**，多出来的以 `…` 收尾，并在正文下面给一行
// 「展开全文 / 收起」；点它就展开成完整正文（状态由窗口按"这一行的身份"记，见 `TimelineWindow`）。
//
// 探针可读性：`textLines` / `naturalLines` / `truncated` / `expanded` / `shownText` 都由这一个
// 控件报（它就是屏幕上画的那个），窗口不另存一份会漂的副本。
#pragma once

#include <QFont>
#include <QPainter>
#include <QString>
#include <QTextLayout>
#include <QWidget>

#include <memory>

namespace jiwei
{

namespace card_text
{

/// 折行之后**需要几行**（与控件画出来的是同一条口径：任意位置可断、按 `width` 宽）。
int naturalLines(const QString &text, int width, const QFont &font);

/// 只保留前 `maxLines` 行、最后一行以 `…` 收尾的结果。
///
/// 行数由同一次排版带出来：调用方（卡面度量）不必再拿 `shown` 排一遍。
struct Fitted
{
    QString shown;
    bool truncated = false;
    /// 整段输入文字按当前宽度要几行（截断之前）。
    int lineCount = 0;
    /// `shown` 实际占几行；未截断时等于 `lineCount`。
    int shownLines = 0;
};

/// `maxLines <= 0` = 不截断（展开态）。
Fitted fit(const QString &text, int width, int maxLines, const QFont &font);

/// 「展开全文 / 收起」那一行的高度（正文行高 + 一点余量）。
int toggleHeight(const QFont &font);

/// 画一行"可点的小字"（12px、强调色、悬停更深、左对齐居中）：卡片正文那一行
/// 「展开全文 / 收起」与附件区那一行「展开更多 / 收起」**共用这一份**。
///
/// 为什么值得一个函数：两处的字号、悬停色、左对齐与垂直居中必须**长一样**，各写一遍就会漂
/// （漂了也没人报错，只是两行看着不像一家人）。字体从 `painter` 当前字体派生成 12px，
/// 所以两处的基准字号仍由各自的控件决定。
void paintLinkRow(QPainter &painter, const QRect &rect, const QString &label, bool hovered);

} // namespace card_text

/// 卡片正文（见文件头）。
class CardText : public QWidget
{
    Q_OBJECT

public:
    explicit CardText(QWidget *parent = nullptr);

    /// 排版缓存探针（`--card-text-probe` 读）：这一进程里各控件累计的布局构建次数。
    /// `fitBuilds` = 对整段正文做 QTextLayout 的次数；`paintLayoutBuilds` = 为了 draw
    /// 另建一次布局的次数；`cacheHits` = 输入没变、直接复用已排好结果的次数。
    struct CacheCounters
    {
        int fitBuilds = 0;
        int paintLayoutBuilds = 0;
        int cacheHits = 0;
    };
    static CacheCounters debugCacheCounters();
    static void debugResetCacheCounters();

    void setText(const QString &text);
    /// 收起态的行数上限（`<= 0` = 不截断）。展开态由 `setExpanded(true)` 表达。
    void setMaxLines(int lines);
    /// 展开态：整段正文都画出来（不再截断），底下那一行变成「收起」。
    void setExpanded(bool expanded);

    /// 探针/调用方：**按当前宽度**算，这一条现在有没有被截断。
    bool isTruncated() const { return m_truncated; }
    /// 探针：屏幕上真的画出来的那段文字。
    QString shownText() const { return m_shown; }
    /// 探针：整段正文按当前宽度要几行（截断之前）。
    int naturalLines() const;
    /// 探针：正文占了几行（画出来的）。
    int shownLines() const;
    bool isExpanded() const { return m_expanded; }
    /// 展开/收起那一行是否出现（截断了、或者正展开着）。
    bool hasToggle() const;

    /// 探针：那一行开关的矩形（本体坐标；探针据此报告"点哪儿"）。
    QRect debugToggleRect() const { return toggleRect(); }
    /// 探针：走一次「展开全文 / 收起」（与用户点击同一个信号）。
    void debugClickToggle() { emit toggleRequested(); }
    /// 探针：按 `width` 问一次高度（与布局走同一个受保护入口）。
    int debugHeightForWidth(int width) const { return heightForWidth(width); }

signals:
    /// 用户点了「展开全文 / 收起」（窗口据此记状态并重建列表）。
    void toggleRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

private:
    /// “文本 → 已排好的布局”这份小缓存的键与结果（ADR-0106 在卡面上的同一口径）。
    ///
    /// 只缓存**这一个控件当前这一段文字**；随控件生命周期存在与释放，不做跨控件常驻。
    struct LayoutCache
    {
        bool valid = false;
        QString text;
        int width = 1;
        int maxLines = 0;
        bool expanded = false;
        QFont font;
        qreal devicePixelRatio = 1.0;
        QString shown;
        bool truncated = false;
        int lineCount = 0;
        int shownLines = 0;
        /// 画 `shown` 用的布局（未截断时就是整段那份；截断时是短文本那份）。
        std::unique_ptr<QTextLayout> layout;

        bool matches(const QString &textValue, int widthValue, int maxLinesValue,
                     bool expandedValue, const QFont &fontValue, qreal dprValue) const;
    };

    QFont textFont() const;
    /// 按当前宽度取"画什么、几行、要不要那一行开关"（画与量都走它；键不变就复用）。
    void refit() const;
    /// 按指定宽度取同一份结果（`heightForWidth()` 用的是布局传进来的宽度）。
    void ensureLayout(int width) const;
    void invalidateLayout() const;
    QRect toggleRect() const;

    QString m_text;
    int m_maxLines = 4;
    bool m_expanded = false;
    bool m_toggleHovered = false;
    // 每次重算的结果（`paintEvent` 与探针读同一份）
    mutable LayoutCache m_layoutCache;
    mutable QString m_shown;
    mutable bool m_truncated = false;
    mutable int m_shownLines = 0;
};

} // namespace jiwei
