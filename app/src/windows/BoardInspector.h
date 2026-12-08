// 分析板右栏：选中项的工具面板 + 按类型分组的结论/行动列表。
//
// 它只回答两件事：**选中的是什么**（卡 / 区域 / 连线 / 多选），以及**板上有什么**。
// 装配、分组外壳、折叠态、行指纹、空态、色点与主题重染都在 implementation 里；
// 窗口只把「用户想做什么」接走（改角色、拉连线、写回、打开来源、删除、改区域）。
//
// 与来源栏同一条形状（ADR-0103）：行不是一条一个控件去问窗口，而是按 **feed** 已经
// 筛好、分好组的卡在内部按指纹去重；窗口不再持有任何右栏控件。feed 负责“只算变了的”，
// 这一层只负责把结果挂成行（ADR-0120）。
#pragma once

#include <QColor>
#include <QFrame>
#include <QHash>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "data/BoardModel.h"
#include "data/BoardLinkPreset.h"
#include "windows/BoardInspectorFeed.h"

class QAbstractButton;
class QComboBox;
class QDoubleSpinBox;
class QEvent;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSlider;
class QVBoxLayout;

namespace jiwei
{

class FlowLayout;
class MiniSwitch;

/// 此刻选中的是什么。`Mixed` 只显示计数与删除。
struct BoardInspectorSelection
{
    enum class Kind
    {
        None,
        Card,
        Frame,
        Link,
        Mixed,
    };

    Kind kind = Kind::None;
    BoardCard card;            // Kind::Card
    BoardFrame frame;          // Kind::Frame
    BoardLink link;            // Kind::Link
    BoardCard linkFrom;        // Kind::Link：起点卡的文案（空 = 端点不在）
    BoardCard linkTo;          // Kind::Link：终点卡
    int cardCount = 0;
    int linkCount = 0;
    int frameCount = 0;
    /// 选中的卡 id（多选时窗口用它判断“正在编辑的卡还在不在选中集里”）。
    QStringList selectedCardIds;

    /// 选中面板真正会用到的那几项；卡面正文/位置变化不该让右栏重排一次。
    bool samePanel(const BoardInspectorSelection &other) const;
};

class BoardInspector : public QFrame
{
    Q_OBJECT

public:
    explicit BoardInspector(QWidget *parent = nullptr);

    /// 选中项变了：只切面板显隐与文案，不重建行列表。
    void setSelection(const BoardInspectorSelection &selection);

    /// 预设列表变了（新增 / 编辑 / 删除后来自窗口）：重挂文本预设按钮。
    void setLinkPresets(const QVector<BoardLinkPreset> &presets);

    /// 区域改大小的每一拍只改这块面板的尺寸读数，不重刷整块选中面板（ADR-0120）。
    void updateSelectedFrameRect(const QRectF &rect);

    /// 板上的卡（含引用卡，连线摘要要用端点文案）与过滤条件；行按类型分组。
    /// `feed` 是窗口里那一份筛选/分组结果；这里只取它已经算好的组与计数。
    void syncContent(BoardInspectorFeed &feed, int linkCount);

    /// 探针 / 键盘展开某个类型分组（已经展开则什么都不做）。
    void expandGroup(BoardCardRole role);

    /// 右键菜单「编辑连线」：把焦点送进文本输入框并全选，方便直接改字。
    void focusLinkText();

    /// 当前挂着的行数（探针核对「收起不挂行」用）。
    int visibleRowCount() const;

    /// 探针：右栏按钮此刻是否可见 + 文案（不可见 = "-"）。
    QString debugButtonState(const QString &name) const;

    /// 探针（ADR-0120）：右栏这一轮到底扫了几张卡、复制了几张卡、建了几次内容。
    /// 只在探针进程里读；生产路径不在这里做任何分支。
    struct DebugStats
    {
        qint64 scanCards = 0;
        qint64 cardsCopied = 0;
        qint64 contentBuilds = 0;
    };
    void debugResetStats();
    DebugStats debugStats() const;

signals:
    void cardRoleChangeRequested(const QString &cardId, BoardCardRole role);
    void cardTextChangeRequested(const QString &cardId, const QString &text);
    /// 正文样式：字号（像素）/ 颜色（无效色 = 恢复主题默认）/ 加粗 / 斜体 / 对齐。
    void cardTextSizeChangeRequested(const QString &cardId, int pixelSize);
    void cardTextColorChangeRequested(const QString &cardId, const QColor &color);
    void cardTextBoldChangeRequested(const QString &cardId, bool bold);
    void cardTextItalicChangeRequested(const QString &cardId, bool italic);
    void cardTextAlignChangeRequested(const QString &cardId, BoardTextAlign align);
    void cardTextColorPickRequested(const QString &cardId);
    void linkRequested(const QString &fromId, bool bidirectional);
    void linkPresetApplyRequested(const QString &linkId, const QString &presetId);
    void linkPresetAddRequested();
    void linkPresetContextMenuRequested(const QString &presetId, const QPoint &globalPos);
    void linkTextChangeRequested(const QString &linkId, const QString &text);
    void linkTextVisibilityChangeRequested(const QString &linkId, bool visible);
    void linkShapeChangeRequested(const QString &linkId, BoardLinkShape shape);
    void linkDirectionChangeRequested(const QString &linkId, bool bidirectional);
    void linkColorChangeRequested(const QString &linkId, const QColor &color);
    void linkColorPickRequested(const QString &linkId);
    void linkWidthChangeRequested(const QString &linkId, qreal width);
    /// 滑杆拖动中的实时预览：窗口合并成一条撤销步，松手再落定。
    void linkWidthPreviewRequested(const QString &linkId, qreal width);
    void linkWidthEditFinished(const QString &linkId);
    void writeBackRequested(const QString &cardId, BoardWriteBackKind kind);
    void openWriteBackRequested(const QString &cardId);
    void openSourceRequested(const QString &cardId);
    void deleteRequested();
    void frameTitleChangeRequested(const QString &frameId, const QString &title);
    void frameColorChangeRequested(const QString &frameId, const QColor &color);
    void frameColorPickRequested(const QString &frameId);
    void frameResizeRequested(const QString &frameId);
    /// 行被点：窗口负责居中并选中画布上的那张卡。
    void cardActivated(const QString &cardId);
    /// 标题旁的小柄被点了：窗口负责把整栏收起（栏自己不知道布局）。
    void collapseRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    void applySelection();
    void ensureGroups();
    void clearGroup(int role);
    /// 按 card id 复用行：只补建/退役变化的行，内容不变的行走 `InspectorCard::update()`。
    void syncGroup(int role, const QVector<BoardCard> &cards);
    void rebuildGroup(int role);
    void toggleGroup(int role);
    void rebuildList();
    void refreshFrameColors();
    void refreshLinkColors();
    void refreshCardTextStyles();
    /// 选中面板 / 区域面板的展开-收起是同一个动作：整行标题都可点。
    QString selectionEditKey() const;
    void toggleEditPanel(const QString &key);
    void refreshPresetChecks();
    void rebuildLinkPresetButtons();
    void refreshVisibleCount();

    BoardInspectorSelection m_selection;
    BoardInspectorFeed *m_feed = nullptr;
    quint64 m_feedRevision = 0;
    int m_linkCount = 0;
    BoardInspectorCounts m_counts;

    QWidget *m_selectionPanel = nullptr;
    QWidget *m_selectionTitleRow = nullptr;
    QLabel *m_selectionTitle = nullptr;
    QPushButton *m_selectionCollapse = nullptr;
    QWidget *m_selectionBody = nullptr;
    QWidget *m_cardTextField = nullptr;
    QPlainTextEdit *m_cardTextEdit = nullptr;
    QWidget *m_cardStyleBlock = nullptr;
    QVector<QAbstractButton *> m_cardTextSizeButtons;
    QVector<int> m_cardTextSizeValues;
    QPushButton *m_cardTextDefaultColor = nullptr;
    QVector<QAbstractButton *> m_cardTextColorSwatches;
    QPushButton *m_cardTextCustomColor = nullptr;
    QPushButton *m_cardTextBoldButton = nullptr;
    QPushButton *m_cardTextItalicButton = nullptr;
    QVector<QAbstractButton *> m_cardTextAlignButtons;
    QWidget *m_roleField = nullptr;
    QComboBox *m_roleCombo = nullptr;
    QWidget *m_linkBlock = nullptr;
    QWidget *m_linkTextBlock = nullptr;
    QLineEdit *m_linkTextEdit = nullptr;
    MiniSwitch *m_linkTextSwitch = nullptr;
    QWidget *m_linkPresetRow = nullptr;
    FlowLayout *m_linkPresetLayout = nullptr;
    QVector<QAbstractButton *> m_linkTextPresetButtons;
    QVector<QString> m_linkTextPresetIds;
    QVector<BoardLinkPreset> m_linkPresets;
    QWidget *m_linkShapeBlock = nullptr;
    QVector<QAbstractButton *> m_linkShapeButtons;
    QWidget *m_linkDirectionBlock = nullptr;
    QVector<QAbstractButton *> m_linkDirectionButtons;
    QWidget *m_linkColorBlock = nullptr;
    QVector<QAbstractButton *> m_linkColorSwatches;
    QPushButton *m_linkCustomColor = nullptr;
    QWidget *m_linkWidthBlock = nullptr;
    QVector<QAbstractButton *> m_linkWidthButtons;
    QVector<qreal> m_linkWidthValues;
    QSlider *m_linkWidthSlider = nullptr;
    QDoubleSpinBox *m_linkWidthSpin = nullptr;
    QPushButton *m_writeBackButton = nullptr;
    QPushButton *m_processButton = nullptr;
    QPushButton *m_openWriteBackButton = nullptr;
    QPushButton *m_openSourceButton = nullptr;
    QPushButton *m_deleteButton = nullptr;

    QWidget *m_framePanel = nullptr;
    QWidget *m_frameTitleRow = nullptr;
    QLabel *m_frameTitle = nullptr;
    QPushButton *m_frameCollapse = nullptr;
    QWidget *m_frameBody = nullptr;
    QLabel *m_frameSummary = nullptr;
    QLineEdit *m_frameTitleEdit = nullptr;
    QWidget *m_frameColorRow = nullptr;
    QVector<QAbstractButton *> m_frameSwatches;
    QPushButton *m_frameCustomColor = nullptr;

    QLabel *m_visibleCount = nullptr;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_list = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    QLabel *m_empty = nullptr;
    QHash<int, QWidget *> m_groupHeaders;
    QHash<int, QWidget *> m_groupBodies;
    /// 每个分组里按 card id 复用的行；收起/整组退役时一起清掉。
    QHash<int, QHash<QString, QWidget *>> m_groupRows;
    /// 上一次这一组的行序（card id）；没有变化就不重排布局。
    QHash<int, QVector<QString>> m_groupOrder;
    QHash<int, quint64> m_groupSignatures;
    QSet<int> m_collapsedGroups;
    QSet<QString> m_collapsedEditPanels;
    bool m_updating = false;
};

} // namespace jiwei
