// 分析板上的「这一条媒体」：它是什么、能不能播、点了该做什么、每张卡该显示什么。
//
// 这些问题过去散在窗口的八个函数、卡片里、浮层里与来源口径里，各答一遍；
// 现在只有这一处。它**不持播放器、不持像素**：应用级模型（ADR-0113）仍是唯一
// 「谁在响」，浮层仍是画面出口（ADR-0114 的工作区重做把它换成场景 item）。
// 所以这里是**板窗那一侧的 adapter/协调层**：收一份状态值，回答意图与卡面。
//
// 不碰控件、不读磁盘：路径由 `boardMediaAbsolutePath` 拼（纯），
// 「文件在不在 / 多长」由窗口量好放进 `BoardPlaybackCard`——这一层只做判断，
// 因此 `QTEST_APPLESS` 能直接钉住规则。
#pragma once

#include <QString>
#include <QVector>

#include "data/BoardModel.h"

namespace jiwei
{

enum class BoardMediaRole
{
    None,
    Image,
    Video,
    Voice,
};

/// 这一张卡在这一拍里的媒体事实。`durationMs < 0` = 量不出来（角标写 `--:--`）。
struct BoardPlaybackCard
{
    QString id;
    BoardMediaRole role = BoardMediaRole::None;
    QString path; // 绝对路径；空 = 没有可用路径
    bool exists = false;
    /// 墓碑（来源已删除）或文件丢失：不能起播，但仍留在板上。
    bool tombstone = false;
    qint64 durationMs = -1;
    /// 这一条上次停在哪（应用级播放模型的续播点；`-1`/0 = 还没播过）。
    /// 卡面在"没在播"时画它，切走之后进度条不会跳回 0。
    qint64 resumePositionMs = 0;
};

/// 应用级模型这一拍的样子 + 板上的卡 + 当前选中。
struct BoardPlaybackState
{
    QVector<BoardPlaybackCard> cards;
    QString selectedCardId;
    /// 模型里的 id（本仓对视频/语音就是绝对路径）。
    QString currentId;
    bool ownerIsThisBoard = false;
    bool playing = false;
    /// NoMedia / Stopped：没有活着的 source。
    bool stopped = true;
    qint64 positionMs = 0;
    /// 模型量到的总长（`<0` = 还没量出来）：当前那一条比容器头的数更准，
    /// 卡面与时间线语音条一样优先用它。
    qint64 durationMs = -1;
};

enum class BoardPlaybackAction
{
    None,
    PlayVideo,
    PlayVoice,
    SeekVoice,
    /// 已经在放的就是那条视频：暂停/继续由浮层自己那套控制条做。
    ToggleCurrentVideo,
};

struct BoardPlaybackPlan
{
    BoardPlaybackAction action = BoardPlaybackAction::None;
    QString cardId;
    QString path;
    qint64 durationMs = -1;
    qint64 positionMs = -1;
};

/// 一张卡此刻的播放态（窗口原样喂给卡片）。
struct BoardPlaybackFace
{
    QString cardId;
    bool video = false;
    bool voice = false;
    /// 这张卡就是当前那一条（视频暂停也算；语音只有真的在放才算，见 `playing`）。
    bool active = false;
    bool playing = false;
    /// 当前那一条 = 模型位置；已经切走的那一条 = 续播点（卡面因此停在原处）。
    qint64 positionMs = 0;
    /// 当前那一条的模型时长（不是当前时 `-1`，卡面回落到容器头）。
    qint64 durationMs = -1;
};

class BoardPlayback
{
public:
    void setState(const BoardPlaybackState &state) { m_state = state; }
    const BoardPlaybackState &state() const { return m_state; }

    /// 点了这张卡的播放键：视频 → PlayVideo，语音 → PlayVoice，其余 None。
    BoardPlaybackPlan toggle(const QString &cardId) const;
    /// Space / 播放键：在播的语音切暂停，在播的视频交给浮层，否则起播选中的那张。
    BoardPlaybackPlan space() const;
    /// 拖语音那条进度条：只有「在播的那条语音」才接受。
    BoardPlaybackPlan seek(const QString &cardId, qint64 positionMs) const;

    /// 当前在播的那张卡（空 = 这扇窗没有在播的媒体，或 owner 不是它）。
    QString activeCardId() const;
    QString activePath() const;
    bool activeIsVideo() const;

    bool keyboardSpaceOwned() const;
    bool keyboardEscapeOwned() const;

    QVector<BoardPlaybackFace> faces() const;

private:
    const BoardPlaybackCard *cardFor(const QString &cardId) const;
    const BoardPlaybackCard *activeCard() const;

    BoardPlaybackState m_state;
};

/// 卡片的媒体角色（只看类别；能不能播看 `tombstone` 与 `exists`）。
BoardMediaRole boardMediaRoleOf(const BoardCard &card);

/// 卡片的绝对媒体路径（非视频/语音或没有路径时为空）。
QString boardMediaAbsolutePath(const BoardCard &card, const QString &dataPath);

} // namespace jiwei
