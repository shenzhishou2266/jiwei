#include "windows/BoardPlayback.h"

#include "data/TimelineAttachments.h"
#include "windows/AttachmentStore.h"

namespace jiwei
{

BoardMediaRole boardMediaRoleOf(const BoardCard &card)
{
    if (card.kind != BoardCardKind::Attachment) {
        return BoardMediaRole::None;
    }
    switch (card.sourceKind) {
    case AttachmentKind::kImage: return BoardMediaRole::Image;
    case AttachmentKind::kVideo: return BoardMediaRole::Video;
    case AttachmentKind::kVoice: return BoardMediaRole::Voice;
    default: break;
    }
    return BoardMediaRole::None;
}

QString boardMediaAbsolutePath(const BoardCard &card, const QString &dataPath)
{
    if (card.kind != BoardCardKind::Attachment || card.sourcePath.isEmpty()) {
        return QString();
    }
    if (card.sourceKind != AttachmentKind::kVideo
        && card.sourceKind != AttachmentKind::kVoice) {
        return QString();
    }
    return attachment_store::attachmentFullPath(dataPath, card.sourcePath);
}

const BoardPlaybackCard *BoardPlayback::cardFor(const QString &cardId) const
{
    for (const BoardPlaybackCard &card : m_state.cards) {
        if (card.id == cardId) {
            return &card;
        }
    }
    return nullptr;
}

const BoardPlaybackCard *BoardPlayback::activeCard() const
{
    if (!m_state.ownerIsThisBoard || m_state.stopped || m_state.currentId.isEmpty()) {
        return nullptr;
    }
    for (const BoardPlaybackCard &card : m_state.cards) {
        if ((card.role == BoardMediaRole::Video || card.role == BoardMediaRole::Voice)
            && card.path == m_state.currentId) {
            return &card;
        }
    }
    return nullptr;
}

BoardPlaybackPlan BoardPlayback::toggle(const QString &cardId) const
{
    BoardPlaybackPlan plan;
    const BoardPlaybackCard *card = cardFor(cardId);
    if (card == nullptr || card->path.isEmpty() || card->tombstone || !card->exists) {
        return plan;
    }
    if (card->role == BoardMediaRole::Video) {
        plan.action = BoardPlaybackAction::PlayVideo;
    } else if (card->role == BoardMediaRole::Voice) {
        plan.action = BoardPlaybackAction::PlayVoice;
    } else {
        return plan;
    }
    plan.cardId = card->id;
    plan.path = card->path;
    plan.durationMs = card->durationMs;
    return plan;
}

BoardPlaybackPlan BoardPlayback::space() const
{
    BoardPlaybackPlan plan;
    if (const BoardPlaybackCard *active = activeCard()) {
        if (active->role == BoardMediaRole::Voice) {
            plan.action = BoardPlaybackAction::PlayVoice;
            plan.cardId = active->id;
            plan.path = active->path;
            plan.durationMs = active->durationMs;
            return plan;
        }
        if (active->role == BoardMediaRole::Video) {
            plan.action = BoardPlaybackAction::ToggleCurrentVideo;
            plan.cardId = active->id;
            plan.path = active->path;
            return plan;
        }
    }
    if (m_state.selectedCardId.isEmpty()) {
        return plan;
    }
    return toggle(m_state.selectedCardId);
}

BoardPlaybackPlan BoardPlayback::seek(const QString &cardId, qint64 positionMs) const
{
    BoardPlaybackPlan plan;
    const BoardPlaybackCard *card = cardFor(cardId);
    if (card == nullptr || card->role != BoardMediaRole::Voice || card->path.isEmpty()
        || positionMs < 0 || m_state.currentId != card->path) {
        return plan;
    }
    plan.action = BoardPlaybackAction::SeekVoice;
    plan.cardId = card->id;
    plan.path = card->path;
    plan.positionMs = positionMs;
    return plan;
}

QString BoardPlayback::activeCardId() const
{
    const BoardPlaybackCard *card = activeCard();
    return card != nullptr ? card->id : QString();
}

QString BoardPlayback::activePath() const
{
    const BoardPlaybackCard *card = activeCard();
    return card != nullptr ? card->path : QString();
}

bool BoardPlayback::activeIsVideo() const
{
    const BoardPlaybackCard *card = activeCard();
    return card != nullptr && card->role == BoardMediaRole::Video;
}

bool BoardPlayback::keyboardSpaceOwned() const
{
    if (m_state.ownerIsThisBoard && !m_state.stopped) {
        return true;
    }
    const BoardPlaybackCard *selected = cardFor(m_state.selectedCardId);
    return selected != nullptr
        && (selected->role == BoardMediaRole::Video || selected->role == BoardMediaRole::Voice);
}

bool BoardPlayback::keyboardEscapeOwned() const
{
    return m_state.ownerIsThisBoard && !m_state.stopped;
}

QVector<BoardPlaybackFace> BoardPlayback::faces() const
{
    QVector<BoardPlaybackFace> faces;
    const QString activeId = activeCardId();
    faces.reserve(m_state.cards.size());
    for (const BoardPlaybackCard &card : m_state.cards) {
        if (card.role != BoardMediaRole::Video && card.role != BoardMediaRole::Voice) {
            continue;
        }
        BoardPlaybackFace face;
        face.cardId = card.id;
        face.video = card.role == BoardMediaRole::Video;
        face.voice = card.role == BoardMediaRole::Voice;
        face.active = !activeId.isEmpty() && card.id == activeId;
        face.playing = face.active && m_state.playing;
        // 当前那一条用模型位置；切走的那一条用**续播点**——卡面上的进度条因此停在
        // 上次离开的地方，而不是跳回 0（ADR-0115）。没在播仍然不亮「正在播」。
        face.positionMs = face.active ? m_state.positionMs : qMax<qint64>(0, card.resumePositionMs);
        face.durationMs = face.active ? m_state.durationMs : -1;
        faces.append(face);
    }
    return faces;
}

} // namespace jiwei
