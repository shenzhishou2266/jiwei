// 板内播放：媒体角色、能不能播、点了做什么、每张卡的播放态、键盘归谁。
//
// 不建窗口、不建播放器：状态是一份值，答案也是一份值。
#include "windows/BoardPlayback.h"

#include <QTest>

#include "data/TimelineAttachments.h"

namespace jiwei
{

namespace
{

BoardCard attachment(int kind, const QString &path)
{
    BoardCard card;
    card.id = QStringLiteral("card-%1").arg(kind);
    card.kind = BoardCardKind::Attachment;
    card.sourceKind = kind;
    card.sourcePath = path;
    return card;
}

BoardPlaybackCard playable(const QString &id, BoardMediaRole role, const QString &path)
{
    BoardPlaybackCard card;
    card.id = id;
    card.role = role;
    card.path = path;
    card.exists = true;
    card.durationMs = 65000;
    return card;
}

BoardPlaybackState stateOf(const QVector<BoardPlaybackCard> &cards)
{
    BoardPlaybackState state;
    state.cards = cards;
    return state;
}

} // namespace

class BoardPlaybackTest : public QObject
{
    Q_OBJECT

private slots:
    void roleFollowsTheAttachmentKind()
    {
        QVERIFY(boardMediaRoleOf(attachment(AttachmentKind::kImage, QStringLiteral("a.png")))
                == BoardMediaRole::Image);
        QVERIFY(boardMediaRoleOf(attachment(AttachmentKind::kVideo, QStringLiteral("a.mp4")))
                == BoardMediaRole::Video);
        QVERIFY(boardMediaRoleOf(attachment(AttachmentKind::kVoice, QStringLiteral("a.m4a")))
                == BoardMediaRole::Voice);
        QVERIFY(boardMediaRoleOf(attachment(AttachmentKind::kOther, QStringLiteral("a.pdf")))
                == BoardMediaRole::None);
        QVERIFY(boardMediaRoleOf(BoardCard{}) == BoardMediaRole::None);
    }

    void absolutePathOnlyForMedia()
    {
        QCOMPARE(boardMediaAbsolutePath(attachment(AttachmentKind::kVideo, QStringLiteral("v/a.mp4")),
                                        QStringLiteral("D:/data")),
                 QStringLiteral("D:/data/v/a.mp4"));
        QVERIFY(boardMediaAbsolutePath(attachment(AttachmentKind::kImage, QStringLiteral("a.png")),
                                       QStringLiteral("D:/data"))
                    .isEmpty());
        QVERIFY(boardMediaAbsolutePath(attachment(AttachmentKind::kVideo, QString()), QStringLiteral("D:/data"))
                    .isEmpty());
    }

    void toggleRejectsTombstoneAndMissingFile()
    {
        BoardPlayback playback;
        BoardPlaybackCard card = playable(QStringLiteral("c1"), BoardMediaRole::Video,
                                          QStringLiteral("D:/v/a.mp4"));
        card.tombstone = true;
        playback.setState(stateOf({card}));
        QVERIFY(playback.toggle(QStringLiteral("c1")).action == BoardPlaybackAction::None);

        card.tombstone = false;
        card.exists = false;
        playback.setState(stateOf({card}));
        QVERIFY(playback.toggle(QStringLiteral("c1")).action == BoardPlaybackAction::None);
    }

    void togglePlansVideoAndVoice()
    {
        BoardPlayback playback;
        playback.setState(stateOf(
            {playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4")),
             playable(QStringLiteral("a"), BoardMediaRole::Voice, QStringLiteral("D:/v/a.m4a")),
             playable(QStringLiteral("i"), BoardMediaRole::Image, QStringLiteral("D:/v/a.png"))}));

        const BoardPlaybackPlan video = playback.toggle(QStringLiteral("v"));
        QVERIFY(video.action == BoardPlaybackAction::PlayVideo);
        QCOMPARE(video.path, QStringLiteral("D:/v/a.mp4"));
        QCOMPARE(video.durationMs, 65000);

        QVERIFY(playback.toggle(QStringLiteral("a")).action == BoardPlaybackAction::PlayVoice);
        QVERIFY(playback.toggle(QStringLiteral("i")).action == BoardPlaybackAction::None);
        QVERIFY(playback.toggle(QStringLiteral("ghost")).action == BoardPlaybackAction::None);
    }

    void toggleTargetsTheClickedCardNotThePausedOne()
    {
        // 回归：暂停着一条录音时点别的卡（另一条录音或视频），意图必须是**被点的那一张**。
        // 以前板窗把这个信号接到"当前那一条"（`space()`），于是暂停的录音会被再放起来，
        // 或者视频停着时点录音只动视频——两条本来无关的媒体看起来就"互斥"了。
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("a"), BoardMediaRole::Voice, QStringLiteral("D:/v/a.m4a")),
             playable(QStringLiteral("b"), BoardMediaRole::Voice, QStringLiteral("D:/v/b.m4a")),
             playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4"))});
        state.currentId = QStringLiteral("D:/v/a.m4a");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        state.playing = false; // 已暂停
        state.positionMs = 3200;
        playback.setState(state);

        const BoardPlaybackPlan otherVoice = playback.toggle(QStringLiteral("b"));
        QVERIFY(otherVoice.action == BoardPlaybackAction::PlayVoice);
        QCOMPARE(otherVoice.cardId, QStringLiteral("b"));
        QCOMPARE(otherVoice.path, QStringLiteral("D:/v/b.m4a"));

        const BoardPlaybackPlan video = playback.toggle(QStringLiteral("v"));
        QVERIFY(video.action == BoardPlaybackAction::PlayVideo);
        QCOMPARE(video.cardId, QStringLiteral("v"));
        QCOMPARE(video.path, QStringLiteral("D:/v/a.mp4"));

        // 点回暂停着的那一条：仍然交给它自己（由模型决定继续放）。
        const BoardPlaybackPlan same = playback.toggle(QStringLiteral("a"));
        QVERIFY(same.action == BoardPlaybackAction::PlayVoice);
        QCOMPARE(same.cardId, QStringLiteral("a"));
    }

    void activeCardNeedsOwnerAndLiveSource()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4"))});
        state.currentId = QStringLiteral("D:/v/a.mp4");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        playback.setState(state);
        QCOMPARE(playback.activeCardId(), QStringLiteral("v"));
        QVERIFY(playback.activeIsVideo());

        state.ownerIsThisBoard = false;
        playback.setState(state);
        QVERIFY(playback.activeCardId().isEmpty());

        state.ownerIsThisBoard = true;
        state.stopped = true;
        playback.setState(state);
        QVERIFY(playback.activeCardId().isEmpty());
    }

    void facesMarkOnlyTheActiveCard()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4")),
             playable(QStringLiteral("a"), BoardMediaRole::Voice, QStringLiteral("D:/v/a.m4a"))});
        state.currentId = QStringLiteral("D:/v/a.m4a");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        state.playing = true;
        state.positionMs = 1200;
        state.durationMs = 65000;
        playback.setState(state);

        const QVector<BoardPlaybackFace> faces = playback.faces();
        QCOMPARE(faces.size(), 2);
        for (const BoardPlaybackFace &face : faces) {
            if (face.cardId == QStringLiteral("a")) {
                QVERIFY(face.voice);
                QVERIFY(face.active);
                QVERIFY(face.playing);
                QCOMPARE(face.positionMs, 1200);
                QCOMPARE(face.durationMs, 65000);
            } else {
                QVERIFY(face.video);
                QVERIFY(!face.active);
                QVERIFY(!face.playing);
                QCOMPARE(face.positionMs, 0);
                QCOMPARE(face.durationMs, -1);
            }
        }
    }

    void inactiveCardsKeepTheirResumePosition()
    {
        // 切走的那一条卡面要停在续播点（ADR-0115），不能因为"不是当前"就归零。
        BoardPlayback playback;
        BoardPlaybackCard left = playable(QStringLiteral("a"), BoardMediaRole::Voice,
                                          QStringLiteral("D:/v/a.m4a"));
        left.resumePositionMs = 12000;
        BoardPlaybackCard current = playable(QStringLiteral("b"), BoardMediaRole::Voice,
                                             QStringLiteral("D:/v/b.m4a"));
        BoardPlaybackState state = stateOf({left, current});
        state.currentId = QStringLiteral("D:/v/b.m4a");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        state.playing = true;
        state.positionMs = 3000;
        playback.setState(state);

        for (const BoardPlaybackFace &face : playback.faces()) {
            if (face.cardId == QStringLiteral("a")) {
                QVERIFY(!face.active);
                QVERIFY(!face.playing);
                QCOMPARE(face.positionMs, 12000);
            } else {
                QVERIFY(face.active);
                QVERIFY(face.playing);
                QCOMPARE(face.positionMs, 3000);
            }
        }
    }

    void spaceTogglesTheActiveVoice()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf({playable(QStringLiteral("a"), BoardMediaRole::Voice,
                                                      QStringLiteral("D:/v/a.m4a"))});
        state.currentId = QStringLiteral("D:/v/a.m4a");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        state.playing = true;
        playback.setState(state);

        const BoardPlaybackPlan plan = playback.space();
        QVERIFY(plan.action == BoardPlaybackAction::PlayVoice);
        QCOMPARE(plan.cardId, QStringLiteral("a"));
    }

    void spaceHandsActiveVideoToTheOverlay()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4"))});
        state.currentId = QStringLiteral("D:/v/a.mp4");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        state.playing = true;
        playback.setState(state);

        QVERIFY(playback.space().action == BoardPlaybackAction::ToggleCurrentVideo);
    }

    void spaceFallsBackToTheSelectedCard()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4")),
             playable(QStringLiteral("i"), BoardMediaRole::Image, QStringLiteral("D:/v/a.png"))});
        state.selectedCardId = QStringLiteral("v");
        playback.setState(state);

        QVERIFY(playback.space().action == BoardPlaybackAction::PlayVideo);

        state.selectedCardId.clear();
        playback.setState(state);
        QVERIFY(playback.space().action == BoardPlaybackAction::None);
    }

    void seekOnlyAppliesToThePlayingVoice()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("a"), BoardMediaRole::Voice, QStringLiteral("D:/v/a.m4a")),
             playable(QStringLiteral("b"), BoardMediaRole::Voice, QStringLiteral("D:/v/b.m4a"))});
        state.currentId = QStringLiteral("D:/v/a.m4a");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        playback.setState(state);

        const BoardPlaybackPlan plan = playback.seek(QStringLiteral("a"), 3000);
        QVERIFY(plan.action == BoardPlaybackAction::SeekVoice);
        QCOMPARE(plan.positionMs, 3000);

        QVERIFY(playback.seek(QStringLiteral("b"), 3000).action == BoardPlaybackAction::None);
        QVERIFY(playback.seek(QStringLiteral("a"), -1).action == BoardPlaybackAction::None);
    }

    void keyboardOwnershipFollowsWhatIsPlayingOrSelected()
    {
        BoardPlayback playback;
        BoardPlaybackState state = stateOf(
            {playable(QStringLiteral("v"), BoardMediaRole::Video, QStringLiteral("D:/v/a.mp4"))});
        playback.setState(state);
        QVERIFY(!playback.keyboardSpaceOwned());
        QVERIFY(!playback.keyboardEscapeOwned());

        state.selectedCardId = QStringLiteral("v");
        playback.setState(state);
        QVERIFY(playback.keyboardSpaceOwned());
        QVERIFY(!playback.keyboardEscapeOwned());

        state.selectedCardId.clear();
        state.currentId = QStringLiteral("D:/v/a.mp4");
        state.ownerIsThisBoard = true;
        state.stopped = false;
        state.playing = true;
        playback.setState(state);
        QVERIFY(playback.keyboardSpaceOwned());
        QVERIFY(playback.keyboardEscapeOwned());
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardPlaybackTest)

#include "BoardPlaybackTest.moc"
