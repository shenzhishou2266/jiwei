// 分析板的来源 → 卡片映射（纯口径）。
//
// Phase 3 的来源栏把三种东西拖到板上：时间线条目、单个附件、子目标。它们都是**引用卡**：
// 板上存的是稳定身份 + 一份快照，内容由板窗在数据变化后按当前目标数据就地刷新
// （见 ADR-0099）。这一层只做“哪一种来源长成哪一张卡 / 两张卡是不是同一个来源 /
// 来源没了以后墓碑怎么写 / 墓碑能不能变回便签”，不碰控件、不读磁盘。
//
// 身份口径（与数据层的稳定 id 一致）：
//   - 时间线条目：`sourceGoalId + sourceEntryId`（TimelineEntry.Id；**不是** timelineRowKey）
//   - 单个附件：`sourceGoalId + sourceKind + sourcePath`
//   - 子目标：`sourceGoalId`（子目标自己的 id）
//
// 快照只在“来源暂时读不到 / 已删除 / 文件找不到”时回退；来源在的时候卡片跟着来源活更新。
#pragma once

#include <QByteArray>
#include <QColor>
#include <QRectF>
#include <QString>
#include <QVector>

#include "data/BoardModel.h"
#include "data/TimelineAttachments.h"
#include "pages/goalrow.h"

namespace jiwei
{

struct TimelineEntrySnapshot; // data/GoalRepository.h（这里只按引用使用）

/// 拖放与来源栏共用的一枚“来源引用”。它不是卡片：卡片是板上那一份。
struct BoardSourceRef
{
    BoardCardKind kind = BoardCardKind::Entry;
    /// Entry/Attachment 是板所属的目标；Goal 是子目标自己的 id。
    QString goalId;
    QString entryId; // Entry
    QString path;    // Attachment
    int sourceKind = -1; // Attachment（0..3）

    bool operator==(const BoardSourceRef &other) const
    {
        return kind == other.kind && goalId == other.goalId && entryId == other.entryId
            && path == other.path && sourceKind == other.sourceKind;
    }
    bool operator!=(const BoardSourceRef &other) const { return !(*this == other); }
};

/// 拖放 MIME：来源栏写、画布读。内容是一个小 JSON（不是板文件的一部分）。
QString boardSourceMimeType();
QByteArray boardSourceDragData(const BoardSourceRef &ref);
bool boardSourceFromDragData(const QByteArray &data, BoardSourceRef *out);

/// 来源的唯一身份（去重用）。空串 = 这张卡不是引用卡 / 身份不完整。
QString boardSourceKey(const BoardSourceRef &ref);
QString boardCardSourceKey(const BoardCard &card);
bool boardCardMatchesSource(const BoardCard &card, const BoardSourceRef &ref);
const BoardCard *boardCardForSource(const BoardDocument &document, const BoardSourceRef &ref);

/// 展示文案（引用卡与来源栏共用，避免两处各写一份）。
QString boardEntryDate(qint64 timestamp);       // “05-28”
QString boardAttachmentFileName(const QString &path);
QString boardAttachmentKindLabel(int kind);     // 图片 / 视频 / 语音 / 附件
QString boardGoalStatusLabel(int status);       // 进行中 / 已完成 / 已失败 / 已搁置
QString boardSourceStateText(BoardSourceState state);
QString boardCardRoleLabel(BoardCardRole role);  // 便签 / 问题 / 假设 / 结论 / 行动
/// 角色色的唯一出处：卡面左边条、卡头类型与右栏分组色点都读它。
QColor boardCardRoleColor(BoardCardRole role);
QString boardLinkKindLabel(BoardLinkKind kind);  // 支持 / 反驳 / 导致 / 相关
/// 关系色的唯一出处：画布连线、右栏色点与预设默认色都读它，避免四处各存一套十六进制。
QColor boardLinkKindColor(BoardLinkKind kind);
QString boardLinkShapeLabel(BoardLinkShape shape); // 曲线 / 直线 / 手动
/// 线上一行字：用户自定义优先，空时回退到类型默认文案。
QString boardLinkText(const BoardLink &link);
/// 线上**实际可见**的字：显示开关关闭时只取自定义文本，不回落类型默认词。
QString boardLinkVisibleText(const BoardLink &link);
QString boardLinkDirectionLabel(bool bidirectional); // 单向 / 双向
/// 类型筛选的展示文案（右栏空态与按钮 tooltip 用）：全部 / 结论 · 行动 / 全部便签。
QString boardRoleFilterLabel(BoardRoleMask mask);

/// 同一对卡（有序）同一类型只允许一条；不同关系可以并存。
bool boardHasLink(const BoardDocument &document, const QString &from, const QString &to,
                  BoardLinkKind kind);
/// 这两张卡之间有没有任何连线（不分方向与类型）：新连线只选方向，用它去重。
bool boardHasLinkBetween(const BoardDocument &document, const QString &from, const QString &to);

/// 板的搜索与类型筛选：纯判据，场景只负责隐藏/显示。
bool boardCardIsOutcome(const BoardCard &card);
QString boardCardSearchText(const BoardCard &card);
/// 可搜文本的大小写折叠形态：筛选用它缓存一次，后续只做 `contains(折叠后的搜索词)`。
QString boardCardSearchTextFolded(const BoardCard &card);
bool boardCardMatchesSearch(const BoardCard &card, const QString &search);

/// 当前目标的**直接子目标**。`flattenRows()` 的扁平行不填 `parentId`，所以按 DFS 序 +
/// 相对深度取：目标那一行之后、深度恰为它 +1 的那一段。目标不在列表里 → 空。
QVector<GoalRow> boardDirectChildGoals(const QVector<GoalRow> &rows, const QString &goalId);

/// 来源 → 快照。`durationText` 由调用方用现有媒体/时长口径算好传进来
/// （这一层不读盘，也不重复时长文案的实现）。
BoardCardSnapshot boardEntrySnapshot(const TimelineEntrySnapshot &entry);
BoardCardSnapshot boardAttachmentSnapshot(int kind, const QString &path, bool fileExists,
                                          const QString &durationText = QString());
BoardCardSnapshot boardGoalSnapshot(const GoalRow &row, const QString &durationText);

/// 来源 → 新卡（身份 + 快照；位置与所属区域由调用方给）。
BoardCard boardEntryCard(const QString &goalId, const TimelineEntrySnapshot &entry,
                         const QRectF &rect);
BoardCard boardAttachmentCard(const QString &goalId, const BoardSourceRef &attachment,
                              bool fileExists, const QString &durationText, const QRectF &rect);
BoardCard boardGoalCard(const QString &goalId, const GoalRow &row, const QString &durationText,
                        const QRectF &rect);

/// 来源还在时**就地**更新快照（不换 id、不碰 rect、不碰位置）。
/// 返回 true = 卡面真的变了（调用方据此决定要不要重绘/存盘）。
bool boardApplyEntry(BoardCard &card, const TimelineEntrySnapshot &entry);
bool boardApplyAttachment(BoardCard &card, bool fileExists, const QString &durationText);
bool boardApplyGoal(BoardCard &card, const GoalRow &row, const QString &durationText);

/// 来源不在了/读不到/文件丢了：只动状态与快照，卡本身留着。
void boardMarkSourceState(BoardCard &card, BoardSourceState state);

/// 板内媒体（视频 / 语音）的**播放源还在不在**（实现票 06）：`id` 是模型里的绝对路径。
///
/// 只认「仍在板上、而且是视频或语音附件」的卡：卡被删掉、来源变成墓碑、文件丢失都不算还在；
/// `Unavailable`（来源暂时读不到）不是删除，照旧算在——那一拍停播会把"后台读一次失败"
/// 当成"用户删了附件"。撤销把卡拿回来只是恢复卡面，播放状态早已回到 `NoMedia`，
/// 这一条判定本身**不做任何恢复**。
bool boardVideoSourceStillReferenced(const QVector<BoardCard> &cards, const QString &dataPath,
                                     const QString &id);

/// “保留为便签”：把引用卡变成板自己的内容（保留 id/位置/区域/写回凭据），
/// 清掉软链接与墓碑态。快照里的文字成为便签正文。
BoardCard boardCardKeptAsNote(const BoardCard &card);

} // namespace jiwei
