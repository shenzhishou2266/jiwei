// 分析板的数据模型：板自己拥有的布局、连线、便签，以及引用卡的快照/软链接。
//
// 这一层**不碰控件**，也不碰 goals.json：板是独立文件（<dataPath>/boards/<goalId>.json），
// 由 data/BoardStore 读写。时间线条目/附件/子目标在板上是**引用卡**：
// 存稳定 id（时间线条目用 TimelineEntry.Id，附件用路径，子目标用目标 id）+ 一份快照回退。
// 引用卡的内容由板窗在 DataChange 后按当前目标数据就地刷新；快照只负责
// “源暂时读不到/已删除”时仍能显示最后看到的样子。
//
// 枚举在磁盘上写**名字**（"Note" / "Supports" / "Blue"），不写数字：
// 这是新文件、只有 C++ 端读写，名字比编号好排查；未知名字按坏文件报错，
// 不让一条读不懂的卡悄悄变成另一种语义。
#pragma once

#include <QJsonObject>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

namespace jiwei
{

/// 卡片的来源。
enum class BoardCardKind
{
    Note,       // 板自己拥有的便签
    Entry,      // 时间线条目引用
    Attachment, // 单个附件引用
    Goal,       // 子目标引用
};

/// 便签的语义；引用卡一律是 Note。
enum class BoardCardRole
{
    Note,
    Question,
    Hypothesis,
    Conclusion,
    Action,
};

/// 卡片正文的水平对齐。旧板文件没有这个字段时按左对齐读。
enum class BoardTextAlign
{
    Left,
    Center,
    Right,
};

enum class BoardLinkKind
{
    Supports,
    Refutes,
    Causes,
    Related,
};

/// 连线的走形。`Curve` 是自动贝塞尔（旧板文件没有这个字段时就是它）；
/// `Manual` 用 `BoardLink::bend` 存一个经过点相对两锚点中点的偏移。
enum class BoardLinkShape
{
    Curve,
    Straight,
    Manual,
};

/// 连线粗细的默认值与可写范围（世界坐标像素）。
inline constexpr qreal kBoardLinkDefaultWidth = 2.0;
inline constexpr qreal kBoardLinkMinWidth = 1.0;
inline constexpr qreal kBoardLinkMaxWidth = 8.0;

/// 卡片正文的字号范围（像素）。`0` = 跟随主题正文档位（`board_type::kBody`）；
/// 旧板文件没有这个字段时就是 0。范围之外的写入按两端夹住。
inline constexpr int kBoardCardMinTextSize = 10;
inline constexpr int kBoardCardMaxTextSize = 24;

enum class BoardFrameTone
{
    Blue,
    Orange,
    Purple,
    Green,
};

/// 引用卡此刻与来源的关系。
///
/// 快照永远留着：来源不在了卡片还要能显示最后看到的样子（ADR-0099）。
/// `MissingFile` 只用于附件卡——文件丢了，但那条引用还在（与 `来源已删除` 分开）。
enum class BoardSourceState
{
    Live,        // 来源在，卡片跟着它活更新
    Deleted,     // 来源条目/子目标已删除（墓碑）
    Unavailable, // 读取失败，暂时读不到（不是删除）
    MissingFile, // 附件文件找不到（沿用 MissingAttachment 的口径）
};

/// 写回目标的三条出口。`None` = 还没写回。
enum class BoardWriteBackKind
{
    None,
    Decision,        // 时间线的一条决策
    SubGoal,         // 当前目标下的子目标
    ProcessAnalysis, // 追加到目标的“过程分析”
};

QString boardCardKindName(BoardCardKind kind);
bool boardCardKindFromName(const QString &name, BoardCardKind *out);
QString boardCardRoleName(BoardCardRole role);
bool boardCardRoleFromName(const QString &name, BoardCardRole *out);
QString boardTextAlignName(BoardTextAlign align);
bool boardTextAlignFromName(const QString &name, BoardTextAlign *out);
QString boardLinkKindName(BoardLinkKind kind);
bool boardLinkKindFromName(const QString &name, BoardLinkKind *out);
QString boardLinkShapeName(BoardLinkShape shape);
bool boardLinkShapeFromName(const QString &name, BoardLinkShape *out);
QString boardFrameToneName(BoardFrameTone tone);
bool boardFrameToneFromName(const QString &name, BoardFrameTone *out);
QString boardSourceStateName(BoardSourceState state);
bool boardSourceStateFromName(const QString &name, BoardSourceState *out);
QString boardWriteBackKindName(BoardWriteBackKind kind);
bool boardWriteBackKindFromName(const QString &name, BoardWriteBackKind *out);

/// 新卡/新连线的 id。板文件里的 id 只用来互相引用，不跨设备；
/// 用 QUuid 足够，且不引入新依赖。
QString newBoardId(const QString &prefix = QStringLiteral("card"));

/// 引用卡带的那份快照：源在的时候以实时数据为准，这份只在读不到/已删除时回退。
struct BoardCardSnapshot
{
    QString title;          // 时间线条目标题 / 附件名 / 子目标标题
    QString text;           // 时间线条目正文（附件/子目标不用）
    QString date;           // 时间线条目的展示日期
    int entryType = -1;     // TimelineKind 的磁盘编号（0..3）；非条目卡为 -1
    int attachmentCount = 0;
    QString status;         // 子目标状态
    QString duration;       // 子目标/语音/视频时长
    QString meta;           // 图片/视频的“图片 · 2 张”这一类展示文本
    int tone = 0;           // 图片/视频缩略图占位色（0..2）
};

inline bool operator==(const BoardCardSnapshot &left, const BoardCardSnapshot &right)
{
    return left.title == right.title && left.text == right.text && left.date == right.date
        && left.entryType == right.entryType
        && left.attachmentCount == right.attachmentCount && left.status == right.status
        && left.duration == right.duration && left.meta == right.meta
        && left.tone == right.tone;
}

inline bool operator!=(const BoardCardSnapshot &left, const BoardCardSnapshot &right)
{
    return !(left == right);
}

/// 一次写回留下的凭据。`text` 是写回那一刻的卡面文字，用来判断之后有没有改动。
struct BoardWriteBack
{
    BoardWriteBackKind kind = BoardWriteBackKind::None;
    QString targetId; // Decision: 时间线条目 id；SubGoal: 目标 id；ProcessAnalysis 不用
    QString label;    // “决策 · 03-18” / “子目标 · 03-18”
    QString text;
    qint64 at = 0;    // epoch 秒
};

inline bool operator==(const BoardWriteBack &left, const BoardWriteBack &right)
{
    return left.kind == right.kind && left.targetId == right.targetId
        && left.label == right.label && left.text == right.text && left.at == right.at;
}

inline bool operator!=(const BoardWriteBack &left, const BoardWriteBack &right)
{
    return !(left == right);
}

struct BoardCard
{
    QString id;
    BoardCardKind kind = BoardCardKind::Note;
    BoardCardRole role = BoardCardRole::Note;
    QString label; // “预期” / “假设 H1”；空时按 role 显示
    QString text;  // 便签正文；引用卡存快照正文（条目内容）
    /// 正文样式：`textSize` 为 0 = 跟随主题正文档（12px）；`textColor` 空 = 主题正文色。
    /// 加粗、斜体、对齐只影响卡面正文，不碰卡头与底部 meta。旧板文件缺字段时按默认读。
    int textSize = 0;
    QString textColor; // "#RRGGBB"
    bool textBold = false;
    bool textItalic = false;
    BoardTextAlign textAlign = BoardTextAlign::Left;
    QRectF rect;   // 世界坐标；高度默认在场景里按内容量出来
    /// 用户拖过右下角手柄：`rect` 的宽高就是准数，正文超出时收起为“展开全文”。
    /// 旧板文件没有这个字段，按 false 读，仍是“随内容长高”。
    bool fixedSize = false;
    /// 正文是否展开（默认最多 4 行 + 「展开全文」）。这是视图状态，但跟着板存，
    /// 重开窗口不会又把用户展开的长卡缩回去。
    bool expanded = false;
    QString frameId; // 所属区域；空 = 自由区

    // ---- 引用卡的软链接（便签三项都为空）----
    QString sourceGoalId;
    QString sourceEntryId; // TimelineEntry.Id（稳定）
    QString sourcePath;    // 附件路径
    int sourceKind = -1;   // 附件类别（0..3）；非附件为 -1

    BoardCardSnapshot snapshot;
    /// 引用卡与来源的关系；便签恒为 Live。墓碑态也保存到板文件里，
    /// 这样下次打开时在重新读到来源之前就能显示“来源已删除”。
    BoardSourceState sourceState = BoardSourceState::Live;
    BoardWriteBack writeBack;
    int z = 0;
    bool excluded = false; // 假设被排除
};

inline bool operator==(const BoardCard &left, const BoardCard &right)
{
    return left.id == right.id && left.kind == right.kind && left.role == right.role
        && left.label == right.label && left.text == right.text && left.rect == right.rect
        && left.textSize == right.textSize && left.textColor == right.textColor
        && left.textBold == right.textBold && left.textItalic == right.textItalic
        && left.textAlign == right.textAlign
        && left.fixedSize == right.fixedSize && left.expanded == right.expanded
        && left.frameId == right.frameId && left.sourceGoalId == right.sourceGoalId
        && left.sourceEntryId == right.sourceEntryId && left.sourcePath == right.sourcePath
        && left.sourceKind == right.sourceKind && left.snapshot == right.snapshot
        && left.sourceState == right.sourceState && left.writeBack == right.writeBack
        && left.z == right.z && left.excluded == right.excluded;
}

inline bool operator!=(const BoardCard &left, const BoardCard &right)
{
    return !(left == right);
}

/// 类型筛选的位图：0 = 全部；否则按角色位取并集。
/// 只对板自己的便签有意义；引用卡（记录 / 附件 / 子目标）不参与角色筛选。
using BoardRoleMask = quint8;

inline constexpr BoardRoleMask boardRoleBit(BoardCardRole role)
{
    return static_cast<BoardRoleMask>(1u << static_cast<int>(role));
}

inline constexpr BoardRoleMask kAllBoardRolesMask =
    boardRoleBit(BoardCardRole::Note) | boardRoleBit(BoardCardRole::Question)
    | boardRoleBit(BoardCardRole::Hypothesis) | boardRoleBit(BoardCardRole::Conclusion)
    | boardRoleBit(BoardCardRole::Action);

/// 类型筛选：0 = 全部（含引用卡）；非 0 时只留角色命中的便签。
inline bool boardCardMatchesRoleMask(const BoardCard &card, BoardRoleMask mask)
{
    if (mask == 0) {
        return true;
    }
    return card.kind == BoardCardKind::Note && (mask & boardRoleBit(card.role)) != 0;
}

struct BoardLink
{
    QString id;
    QString from;
    QString to;
    BoardLinkKind kind = BoardLinkKind::Related;
    /// 用户自定义的线文本；空 = 用 `kind` 的默认文案（支持 / 反驳 / 导致 / 相关）。
    QString text;
    /// false = 这条线**不显示文本**（`text` 为空也不再回退到 kind 的默认文案）。
    /// 旧板文件没有这个字段时按 true 读。
    bool showText = true;
    /// 最近一次应用的线条标签 id；空 = 没关联标签。用来把后续改的颜色 / 线型 / 粗细
    /// 记回该标签，以及只在它自己的圆点上同步颜色。
    QString presetId;
    /// 用户自选色（`#RRGGBB`）；空 = 用 `kind` 的默认色。旧板文件没有这个字段。
    QString color;
    /// 线宽（世界坐标像素）。默认 2.0；旧板文件没有这个字段时按默认读。
    qreal width = kBoardLinkDefaultWidth;
    /// false = 起点 → 终点；true = 两端都有箭头。
    bool bidirectional = false;
    BoardLinkShape shape = BoardLinkShape::Curve;
    /// 只对 `Manual` 有意义：经过点相对两锚点中点的偏移（世界坐标轴）。
    /// 卡移动时线跟着走，但弯折的幅度与方向保持不变。
    QPointF bend;
};

inline bool operator==(const BoardLink &left, const BoardLink &right)
{
    return left.id == right.id && left.from == right.from && left.to == right.to
        && left.kind == right.kind && left.text == right.text && left.showText == right.showText
        && left.presetId == right.presetId && left.color == right.color
        && left.width == right.width && left.bidirectional == right.bidirectional
        && left.shape == right.shape && left.bend == right.bend;
}

inline bool operator!=(const BoardLink &left, const BoardLink &right)
{
    return !(left == right);
}

struct BoardFrame
{
    QString id;
    QString title;
    QString hint;
    QRectF rect;
    BoardFrameTone tone = BoardFrameTone::Blue;
    /// 用户自选色（`#RRGGBB`）；空 = 用 tone 的默认色。tone 继续保留：
    /// 模板和旧板文件没有这个字段时仍按 tone 画，读不懂的颜色按空处理。
    QString color;
    QString index; // “①”；空则不画序号
};

inline bool operator==(const BoardFrame &left, const BoardFrame &right)
{
    return left.id == right.id && left.title == right.title && left.hint == right.hint
        && left.rect == right.rect && left.tone == right.tone && left.color == right.color
        && left.index == right.index;
}

inline bool operator!=(const BoardFrame &left, const BoardFrame &right)
{
    return !(left == right);
}

struct BoardDocument
{
    int version = 1;
    QString goalId;
    qint64 updatedAt = 0;
    QPointF viewportCenter;
    double zoom = 1.0;
    /// 这份文件里的 Viewport 是用户真的看过的视角（旧文件没有这个标记，打开时走适应）。
    bool viewportSaved = false;
    QVector<BoardFrame> frames;
    QVector<BoardCard> cards;
    QVector<BoardLink> links;

    bool isEmpty() const { return frames.isEmpty() && cards.isEmpty() && links.isEmpty(); }
    BoardCard *card(const QString &id);
    const BoardCard *card(const QString &id) const;
    BoardFrame *frame(const QString &id);
    BoardLink *link(const QString &id);
    const BoardLink *link(const QString &id) const;

    QJsonObject toJson() const;
    /// 读失败时 `error` 非空、返回的文档为空；调用方不要拿半份数据去覆盖界面上已有的板。
    static BoardDocument fromJson(const QJsonObject &object, QString *error = nullptr);
};

} // namespace jiwei
