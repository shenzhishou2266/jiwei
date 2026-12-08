#include "probes/BoardProbeFixtures.h"

#include "data/TimelineAttachments.h"
#include "windows/BoardSource.h"

namespace jiwei
{
namespace probes
{

BoardDocument makeStressBoard(const QString &goalId, const StressBoardSpec &spec)
{
    BoardDocument document;
    document.goalId = goalId;
    document.version = 1;
    document.zoom = 1.0;

    const BoardFrameTone tones[] = {BoardFrameTone::Blue, BoardFrameTone::Orange,
                                    BoardFrameTone::Purple, BoardFrameTone::Green};
    for (int i = 0; i < spec.frames; ++i) {
        BoardFrame frame;
        frame.id = QStringLiteral("stress-frame-%1").arg(i);
        frame.title = QStringLiteral("压力区 %1").arg(i + 1);
        frame.hint = QStringLiteral("500 卡 / 1000 线的平移缩放夹具");
        frame.rect = QRectF((i % 3) * 1900.0 - 30.0, (i / 3) * 1200.0 - 60.0, 1860.0, 1110.0);
        frame.tone = tones[i % 4];
        document.frames.append(frame);
    }

    for (int i = 0; i < spec.imageCards; ++i) {
        BoardSourceRef ref;
        ref.kind = BoardCardKind::Attachment;
        ref.goalId = goalId;
        // 候选 09：给了 `thumbnailPaths` 时每张卡指向**不同**文件；旧调用方只给
        // `thumbnailPath`，20 张仍共用同一张，既有夹具的字段与数值口径不变。
        ref.path = i < spec.thumbnailPaths.size() ? spec.thumbnailPaths.at(i) : spec.thumbnailPath;
        ref.sourceKind = AttachmentKind::kImage;
        BoardCard card = boardAttachmentCard(goalId, ref, !ref.path.isEmpty(), QString(),
                                             QRectF(i * 150.0, -170.0, 136.0, 100.0));
        card.id = QStringLiteral("stress-card-%1").arg(i);
        document.cards.append(card);
    }

    for (int i = 0; i < spec.notes; ++i) {
        BoardCard card;
        card.id = QStringLiteral("stress-card-%1").arg(i + spec.imageCards);
        card.kind = BoardCardKind::Note;
        card.role = BoardCardRole::Note;
        // 每 97 张里放一张别的类型：压力板上也有真实的角色分布可看。
        switch (i % 97) {
        case 0: card.role = BoardCardRole::Hypothesis; break;
        case 1: card.role = BoardCardRole::Conclusion; break;
        case 2: card.role = BoardCardRole::Action; break;
        case 3: card.role = BoardCardRole::Question; break;
        default: break;
        }
        card.text = QStringLiteral("压力卡 %1：用于核对 500 卡 / 1000 线的平移、缩放与低缩放。").arg(i);
        const int columns = qMax(1, spec.columns);
        card.rect = QRectF((i % columns) * 400.0, (i / columns) * 220.0, 220.0, 80.0);
        document.cards.append(card);
    }

    const int totalCards = document.cards.size();
    const auto addLink = [&document, totalCards](int fromIndex, int toIndex, BoardLinkKind kind) {
        BoardLink link;
        link.id = QStringLiteral("stress-link-%1").arg(document.links.size());
        link.from = QStringLiteral("stress-card-%1").arg(fromIndex);
        link.to = QStringLiteral("stress-card-%1").arg(toIndex);
        link.kind = kind;
        document.links.append(link);
    };
    const BoardLinkKind kinds[] = {BoardLinkKind::Supports, BoardLinkKind::Refutes,
                                   BoardLinkKind::Causes, BoardLinkKind::Related};
    for (int i = 0; i < totalCards; ++i) {
        addLink(i, (i + 1) % totalCards, kinds[i % 4]);
    }
    for (int i = 0; i < totalCards; ++i) {
        // 真实板上的连线多是邻近卡：第二圈用短跨距，别让夹具变成 500 根纵横全板的长线。
        addLink(i, (i + 5) % totalCards, kinds[(i + 1) % 4]);
    }
    return document;
}

} // namespace probes
} // namespace jiwei
