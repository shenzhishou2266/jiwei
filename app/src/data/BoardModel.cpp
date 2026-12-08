#include "data/BoardModel.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonValue>
#include <QSet>
#include <QUuid>

namespace jiwei
{

namespace
{

QString stringField(const QJsonObject &object, const char *key)
{
    return object.value(QLatin1String(key)).toString();
}

int intField(const QJsonObject &object, const char *key, int fallback)
{
    return object.value(QLatin1String(key)).toInt(fallback);
}

qint64 int64Field(const QJsonObject &object, const char *key, qint64 fallback)
{
    return object.value(QLatin1String(key)).toInteger(fallback);
}

double doubleField(const QJsonObject &object, const char *key, double fallback)
{
    return object.value(QLatin1String(key)).toDouble(fallback);
}

QJsonObject rectToJson(const QRectF &rect)
{
    QJsonObject object;
    object.insert(QStringLiteral("X"), rect.x());
    object.insert(QStringLiteral("Y"), rect.y());
    object.insert(QStringLiteral("W"), rect.width());
    object.insert(QStringLiteral("H"), rect.height());
    return object;
}

QRectF rectFromJson(const QJsonValue &value, const QRectF &fallback)
{
    if (!value.isObject()) {
        return fallback;
    }
    const QJsonObject object = value.toObject();
    return QRectF(doubleField(object, "X", fallback.x()), doubleField(object, "Y", fallback.y()),
                  doubleField(object, "W", fallback.width()),
                  doubleField(object, "H", fallback.height()));
}

QJsonObject snapshotToJson(const BoardCardSnapshot &snapshot)
{
    QJsonObject object;
    object.insert(QStringLiteral("Title"), snapshot.title);
    object.insert(QStringLiteral("Text"), snapshot.text);
    object.insert(QStringLiteral("Date"), snapshot.date);
    object.insert(QStringLiteral("EntryType"), snapshot.entryType);
    object.insert(QStringLiteral("AttachmentCount"), snapshot.attachmentCount);
    object.insert(QStringLiteral("Status"), snapshot.status);
    object.insert(QStringLiteral("Duration"), snapshot.duration);
    object.insert(QStringLiteral("Meta"), snapshot.meta);
    object.insert(QStringLiteral("Tone"), snapshot.tone);
    return object;
}

BoardCardSnapshot snapshotFromJson(const QJsonValue &value)
{
    BoardCardSnapshot snapshot;
    if (!value.isObject()) {
        return snapshot;
    }
    const QJsonObject object = value.toObject();
    snapshot.title = stringField(object, "Title");
    snapshot.text = stringField(object, "Text");
    snapshot.date = stringField(object, "Date");
    snapshot.entryType = intField(object, "EntryType", -1);
    snapshot.attachmentCount = intField(object, "AttachmentCount", 0);
    snapshot.status = stringField(object, "Status");
    snapshot.duration = stringField(object, "Duration");
    snapshot.meta = stringField(object, "Meta");
    snapshot.tone = intField(object, "Tone", 0);
    return snapshot;
}

QJsonObject writeBackToJson(const BoardWriteBack &writeBack)
{
    QJsonObject object;
    object.insert(QStringLiteral("Kind"), boardWriteBackKindName(writeBack.kind));
    object.insert(QStringLiteral("TargetId"), writeBack.targetId);
    object.insert(QStringLiteral("Label"), writeBack.label);
    object.insert(QStringLiteral("Text"), writeBack.text);
    object.insert(QStringLiteral("At"), static_cast<double>(writeBack.at));
    return object;
}

bool writeBackFromJson(const QJsonValue &value, BoardWriteBack *out, QString *error)
{
    if (!value.isObject()) {
        return true; // 没有写回凭据
    }
    const QJsonObject object = value.toObject();
    const QString name = stringField(object, "Kind");
    if (name.isEmpty()) {
        return true;
    }
    BoardWriteBack writeBack;
    if (!boardWriteBackKindFromName(name, &writeBack.kind)) {
        if (error != nullptr) *error = QStringLiteral("未知的写回类型: %1").arg(name);
        return false;
    }
    writeBack.targetId = stringField(object, "TargetId");
    writeBack.label = stringField(object, "Label");
    writeBack.text = stringField(object, "Text");
    writeBack.at = int64Field(object, "At", 0);
    *out = writeBack;
    return true;
}

} // namespace

QString boardCardKindName(BoardCardKind kind)
{
    switch (kind) {
    case BoardCardKind::Note: return QStringLiteral("Note");
    case BoardCardKind::Entry: return QStringLiteral("Entry");
    case BoardCardKind::Attachment: return QStringLiteral("Attachment");
    case BoardCardKind::Goal: return QStringLiteral("Goal");
    }
    return QStringLiteral("Note");
}

bool boardCardKindFromName(const QString &name, BoardCardKind *out)
{
    if (name == QLatin1String("Note")) { *out = BoardCardKind::Note; return true; }
    if (name == QLatin1String("Entry")) { *out = BoardCardKind::Entry; return true; }
    if (name == QLatin1String("Attachment")) { *out = BoardCardKind::Attachment; return true; }
    if (name == QLatin1String("Goal")) { *out = BoardCardKind::Goal; return true; }
    return false;
}

QString boardCardRoleName(BoardCardRole role)
{
    switch (role) {
    case BoardCardRole::Note: return QStringLiteral("Note");
    case BoardCardRole::Question: return QStringLiteral("Question");
    case BoardCardRole::Hypothesis: return QStringLiteral("Hypothesis");
    case BoardCardRole::Conclusion: return QStringLiteral("Conclusion");
    case BoardCardRole::Action: return QStringLiteral("Action");
    }
    return QStringLiteral("Note");
}

bool boardCardRoleFromName(const QString &name, BoardCardRole *out)
{
    if (name == QLatin1String("Note")) { *out = BoardCardRole::Note; return true; }
    if (name == QLatin1String("Question")) { *out = BoardCardRole::Question; return true; }
    if (name == QLatin1String("Hypothesis")) { *out = BoardCardRole::Hypothesis; return true; }
    if (name == QLatin1String("Conclusion")) { *out = BoardCardRole::Conclusion; return true; }
    if (name == QLatin1String("Action")) { *out = BoardCardRole::Action; return true; }
    return false;
}

QString boardTextAlignName(BoardTextAlign align)
{
    switch (align) {
    case BoardTextAlign::Left: return QStringLiteral("Left");
    case BoardTextAlign::Center: return QStringLiteral("Center");
    case BoardTextAlign::Right: return QStringLiteral("Right");
    }
    return QStringLiteral("Left");
}

bool boardTextAlignFromName(const QString &name, BoardTextAlign *out)
{
    if (name == QLatin1String("Left")) { *out = BoardTextAlign::Left; return true; }
    if (name == QLatin1String("Center")) { *out = BoardTextAlign::Center; return true; }
    if (name == QLatin1String("Right")) { *out = BoardTextAlign::Right; return true; }
    return false;
}

QString boardLinkKindName(BoardLinkKind kind)
{
    switch (kind) {
    case BoardLinkKind::Supports: return QStringLiteral("Supports");
    case BoardLinkKind::Refutes: return QStringLiteral("Refutes");
    case BoardLinkKind::Causes: return QStringLiteral("Causes");
    case BoardLinkKind::Related: return QStringLiteral("Related");
    }
    return QStringLiteral("Related");
}

bool boardLinkKindFromName(const QString &name, BoardLinkKind *out)
{
    if (name == QLatin1String("Supports")) { *out = BoardLinkKind::Supports; return true; }
    if (name == QLatin1String("Refutes")) { *out = BoardLinkKind::Refutes; return true; }
    if (name == QLatin1String("Causes")) { *out = BoardLinkKind::Causes; return true; }
    if (name == QLatin1String("Related")) { *out = BoardLinkKind::Related; return true; }
    return false;
}

QString boardLinkShapeName(BoardLinkShape shape)
{
    switch (shape) {
    case BoardLinkShape::Curve: return QStringLiteral("Curve");
    case BoardLinkShape::Straight: return QStringLiteral("Straight");
    case BoardLinkShape::Manual: return QStringLiteral("Manual");
    }
    return QStringLiteral("Curve");
}

bool boardLinkShapeFromName(const QString &name, BoardLinkShape *out)
{
    if (name == QLatin1String("Curve")) { *out = BoardLinkShape::Curve; return true; }
    if (name == QLatin1String("Straight")) { *out = BoardLinkShape::Straight; return true; }
    if (name == QLatin1String("Manual")) { *out = BoardLinkShape::Manual; return true; }
    return false;
}

QString boardFrameToneName(BoardFrameTone tone)
{
    switch (tone) {
    case BoardFrameTone::Blue: return QStringLiteral("Blue");
    case BoardFrameTone::Orange: return QStringLiteral("Orange");
    case BoardFrameTone::Purple: return QStringLiteral("Purple");
    case BoardFrameTone::Green: return QStringLiteral("Green");
    }
    return QStringLiteral("Blue");
}

bool boardFrameToneFromName(const QString &name, BoardFrameTone *out)
{
    if (name == QLatin1String("Blue")) { *out = BoardFrameTone::Blue; return true; }
    if (name == QLatin1String("Orange")) { *out = BoardFrameTone::Orange; return true; }
    if (name == QLatin1String("Purple")) { *out = BoardFrameTone::Purple; return true; }
    if (name == QLatin1String("Green")) { *out = BoardFrameTone::Green; return true; }
    return false;
}

QString boardSourceStateName(BoardSourceState state)
{
    switch (state) {
    case BoardSourceState::Live: return QStringLiteral("Live");
    case BoardSourceState::Deleted: return QStringLiteral("Deleted");
    case BoardSourceState::Unavailable: return QStringLiteral("Unavailable");
    case BoardSourceState::MissingFile: return QStringLiteral("MissingFile");
    }
    return QStringLiteral("Live");
}

bool boardSourceStateFromName(const QString &name, BoardSourceState *out)
{
    if (name == QLatin1String("Live")) { *out = BoardSourceState::Live; return true; }
    if (name == QLatin1String("Deleted")) { *out = BoardSourceState::Deleted; return true; }
    if (name == QLatin1String("Unavailable")) {
        *out = BoardSourceState::Unavailable;
        return true;
    }
    if (name == QLatin1String("MissingFile")) {
        *out = BoardSourceState::MissingFile;
        return true;
    }
    return false;
}

QString boardWriteBackKindName(BoardWriteBackKind kind)
{
    switch (kind) {
    case BoardWriteBackKind::None: return QString();
    case BoardWriteBackKind::Decision: return QStringLiteral("Decision");
    case BoardWriteBackKind::SubGoal: return QStringLiteral("SubGoal");
    case BoardWriteBackKind::ProcessAnalysis: return QStringLiteral("ProcessAnalysis");
    }
    return QString();
}

bool boardWriteBackKindFromName(const QString &name, BoardWriteBackKind *out)
{
    if (name.isEmpty()) { *out = BoardWriteBackKind::None; return true; }
    if (name == QLatin1String("Decision")) { *out = BoardWriteBackKind::Decision; return true; }
    if (name == QLatin1String("SubGoal")) { *out = BoardWriteBackKind::SubGoal; return true; }
    if (name == QLatin1String("ProcessAnalysis")) {
        *out = BoardWriteBackKind::ProcessAnalysis;
        return true;
    }
    return false;
}

QString newBoardId(const QString &prefix)
{
    return prefix + QLatin1Char('-')
           + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

BoardCard *BoardDocument::card(const QString &id)
{
    for (BoardCard &card : cards) {
        if (card.id == id) return &card;
    }
    return nullptr;
}

const BoardCard *BoardDocument::card(const QString &id) const
{
    for (const BoardCard &card : cards) {
        if (card.id == id) return &card;
    }
    return nullptr;
}

BoardFrame *BoardDocument::frame(const QString &id)
{
    for (BoardFrame &frame : frames) {
        if (frame.id == id) return &frame;
    }
    return nullptr;
}

BoardLink *BoardDocument::link(const QString &id)
{
    for (BoardLink &link : links) {
        if (link.id == id) return &link;
    }
    return nullptr;
}

const BoardLink *BoardDocument::link(const QString &id) const
{
    for (const BoardLink &link : links) {
        if (link.id == id) return &link;
    }
    return nullptr;
}

QJsonObject BoardDocument::toJson() const
{
    QJsonObject root;
    root.insert(QStringLiteral("Version"), version);
    root.insert(QStringLiteral("GoalId"), goalId);
    root.insert(QStringLiteral("UpdatedAt"), static_cast<double>(updatedAt));

    QJsonObject viewport;
    viewport.insert(QStringLiteral("CenterX"), viewportCenter.x());
    viewport.insert(QStringLiteral("CenterY"), viewportCenter.y());
    viewport.insert(QStringLiteral("Zoom"), zoom);
    viewport.insert(QStringLiteral("Saved"), viewportSaved);
    root.insert(QStringLiteral("Viewport"), viewport);

    QJsonArray frameArray;
    for (const BoardFrame &frame : frames) {
        QJsonObject object;
        object.insert(QStringLiteral("Id"), frame.id);
        object.insert(QStringLiteral("Title"), frame.title);
        object.insert(QStringLiteral("Hint"), frame.hint);
        object.insert(QStringLiteral("Rect"), rectToJson(frame.rect));
        object.insert(QStringLiteral("Tone"), boardFrameToneName(frame.tone));
        if (!frame.color.isEmpty()) {
            object.insert(QStringLiteral("Color"), frame.color);
        }
        object.insert(QStringLiteral("Index"), frame.index);
        frameArray.append(object);
    }
    root.insert(QStringLiteral("Frames"), frameArray);

    QJsonArray cardArray;
    for (const BoardCard &card : cards) {
        QJsonObject object;
        object.insert(QStringLiteral("Id"), card.id);
        object.insert(QStringLiteral("Kind"), boardCardKindName(card.kind));
        object.insert(QStringLiteral("Role"), boardCardRoleName(card.role));
        object.insert(QStringLiteral("Label"), card.label);
        object.insert(QStringLiteral("Text"), card.text);
        object.insert(QStringLiteral("Rect"), rectToJson(card.rect));
        if (card.textSize != 0) {
            object.insert(QStringLiteral("TextSize"), card.textSize);
        }
        if (!card.textColor.isEmpty()) {
            object.insert(QStringLiteral("TextColor"), card.textColor);
        }
        if (card.textBold) {
            object.insert(QStringLiteral("TextBold"), true);
        }
        if (card.textItalic) {
            object.insert(QStringLiteral("TextItalic"), true);
        }
        if (card.textAlign != BoardTextAlign::Left) {
            object.insert(QStringLiteral("TextAlign"), boardTextAlignName(card.textAlign));
        }
        if (card.fixedSize) {
            object.insert(QStringLiteral("FixedSize"), true);
        }
        if (card.expanded) {
            object.insert(QStringLiteral("Expanded"), true);
        }
        object.insert(QStringLiteral("FrameId"), card.frameId);
        object.insert(QStringLiteral("SourceGoalId"), card.sourceGoalId);
        object.insert(QStringLiteral("SourceEntryId"), card.sourceEntryId);
        object.insert(QStringLiteral("SourcePath"), card.sourcePath);
        object.insert(QStringLiteral("SourceKind"), card.sourceKind);
        if (card.sourceState != BoardSourceState::Live) {
            object.insert(QStringLiteral("SourceState"), boardSourceStateName(card.sourceState));
        }
        object.insert(QStringLiteral("Snapshot"), snapshotToJson(card.snapshot));
        if (card.writeBack.kind != BoardWriteBackKind::None) {
            object.insert(QStringLiteral("WriteBack"), writeBackToJson(card.writeBack));
        }
        object.insert(QStringLiteral("Z"), card.z);
        object.insert(QStringLiteral("Excluded"), card.excluded);
        cardArray.append(object);
    }
    root.insert(QStringLiteral("Cards"), cardArray);

    QJsonArray linkArray;
    for (const BoardLink &link : links) {
        QJsonObject object;
        object.insert(QStringLiteral("Id"), link.id);
        object.insert(QStringLiteral("From"), link.from);
        object.insert(QStringLiteral("To"), link.to);
        object.insert(QStringLiteral("Kind"), boardLinkKindName(link.kind));
        if (!link.text.isEmpty()) {
            object.insert(QStringLiteral("Text"), link.text);
        }
        if (!link.showText) {
            object.insert(QStringLiteral("ShowText"), false);
        }
        if (!link.presetId.isEmpty()) {
            object.insert(QStringLiteral("PresetId"), link.presetId);
        }
        if (!link.color.isEmpty()) {
            object.insert(QStringLiteral("Color"), link.color);
        }
        if (link.width != kBoardLinkDefaultWidth) {
            object.insert(QStringLiteral("Width"), link.width);
        }
        if (link.bidirectional) {
            object.insert(QStringLiteral("Bidirectional"), true);
        }
        if (link.shape != BoardLinkShape::Curve) {
            object.insert(QStringLiteral("Shape"), boardLinkShapeName(link.shape));
        }
        if (link.shape == BoardLinkShape::Manual && !link.bend.isNull()) {
            object.insert(QStringLiteral("BendX"), link.bend.x());
            object.insert(QStringLiteral("BendY"), link.bend.y());
        }
        linkArray.append(object);
    }
    root.insert(QStringLiteral("Links"), linkArray);
    return root;
}

BoardDocument BoardDocument::fromJson(const QJsonObject &root, QString *error)
{
    BoardDocument document;
    const auto fail = [error](const QString &message) {
        if (error != nullptr) *error = message;
        return BoardDocument{};
    };

    const int version = intField(root, "Version", 1);
    if (version < 1) {
        return fail(QStringLiteral("板文件版本无效: %1").arg(version));
    }
    if (version > 1) {
        return fail(QStringLiteral("板文件版本 %1 太新，当前版本读不了").arg(version));
    }
    document.version = version;
    document.goalId = stringField(root, "GoalId");
    document.updatedAt = int64Field(root, "UpdatedAt", 0);

    const QJsonValue viewportValue = root.value(QStringLiteral("Viewport"));
    if (viewportValue.isObject()) {
        const QJsonObject viewport = viewportValue.toObject();
        document.viewportCenter =
            QPointF(doubleField(viewport, "CenterX", 0.0), doubleField(viewport, "CenterY", 0.0));
        document.zoom = qBound(0.25, doubleField(viewport, "Zoom", 1.0), 2.5);
        document.viewportSaved = viewport.value(QStringLiteral("Saved")).toBool(false);
    }

    const QJsonValue framesValue = root.value(QStringLiteral("Frames"));
    if (framesValue.isArray()) {
        for (const QJsonValue &value : framesValue.toArray()) {
            if (!value.isObject()) {
                return fail(QStringLiteral("Frames 里有一项不是对象"));
            }
            const QJsonObject object = value.toObject();
            BoardFrame frame;
            frame.id = stringField(object, "Id");
            if (frame.id.isEmpty()) {
                return fail(QStringLiteral("区域缺少 Id"));
            }
            frame.title = stringField(object, "Title");
            frame.hint = stringField(object, "Hint");
            frame.rect = rectFromJson(object.value(QStringLiteral("Rect")),
                                      QRectF(0, 0, 280, 500));
            frame.index = stringField(object, "Index");
            const QString tone = stringField(object, "Tone");
            if (!tone.isEmpty() && !boardFrameToneFromName(tone, &frame.tone)) {
                return fail(QStringLiteral("未知的区域色调: %1").arg(tone));
            }
            const QString color = stringField(object, "Color");
            if (!color.isEmpty()) {
                const QColor parsed(color);
                // 颜色写坏不拖垮整块板：按“未设置”回退到 tone。
                if (parsed.isValid()) {
                    frame.color = parsed.name(QColor::HexRgb);
                }
            }
            document.frames.append(frame);
        }
    }

    QSet<QString> cardIds;
    const QJsonValue cardsValue = root.value(QStringLiteral("Cards"));
    if (cardsValue.isArray()) {
        for (const QJsonValue &value : cardsValue.toArray()) {
            if (!value.isObject()) {
                return fail(QStringLiteral("Cards 里有一项不是对象"));
            }
            const QJsonObject object = value.toObject();
            BoardCard card;
            card.id = stringField(object, "Id");
            if (card.id.isEmpty()) {
                return fail(QStringLiteral("卡片缺少 Id"));
            }
            if (cardIds.contains(card.id)) {
                return fail(QStringLiteral("卡片 Id 重复: %1").arg(card.id));
            }
            cardIds.insert(card.id);

            const QString kind = stringField(object, "Kind");
            if (!kind.isEmpty() && !boardCardKindFromName(kind, &card.kind)) {
                return fail(QStringLiteral("未知的卡片类型: %1").arg(kind));
            }
            const QString role = stringField(object, "Role");
            if (!role.isEmpty() && !boardCardRoleFromName(role, &card.role)) {
                return fail(QStringLiteral("未知的卡片角色: %1").arg(role));
            }
            card.label = stringField(object, "Label");
            card.text = stringField(object, "Text");
            const int textSize = intField(object, "TextSize", 0);
            card.textSize = textSize <= 0
                ? 0
                : qBound(kBoardCardMinTextSize, textSize, kBoardCardMaxTextSize);
            const QString textColor = stringField(object, "TextColor");
            if (!textColor.isEmpty()) {
                const QColor parsed(textColor);
                // 颜色写坏不拖垮整块板：按“未设置”回退到主题正文色。
                if (parsed.isValid()) {
                    card.textColor = parsed.name(QColor::HexRgb);
                }
            }
            card.textBold = object.value(QStringLiteral("TextBold")).toBool(false);
            card.textItalic = object.value(QStringLiteral("TextItalic")).toBool(false);
            const QString textAlign = stringField(object, "TextAlign");
            if (!textAlign.isEmpty() && !boardTextAlignFromName(textAlign, &card.textAlign)) {
                return fail(QStringLiteral("未知的正文对齐: %1").arg(textAlign));
            }
            card.rect =
                rectFromJson(object.value(QStringLiteral("Rect")), QRectF(0, 0, 240, 80));
            card.fixedSize = object.value(QStringLiteral("FixedSize")).toBool(false);
            card.expanded = object.value(QStringLiteral("Expanded")).toBool(false);
            card.frameId = stringField(object, "FrameId");
            card.sourceGoalId = stringField(object, "SourceGoalId");
            card.sourceEntryId = stringField(object, "SourceEntryId");
            card.sourcePath = stringField(object, "SourcePath");
            card.sourceKind = intField(object, "SourceKind", -1);
            const QString sourceState = stringField(object, "SourceState");
            if (!sourceState.isEmpty()
                && !boardSourceStateFromName(sourceState, &card.sourceState)) {
                return fail(QStringLiteral("未知的来源状态: %1").arg(sourceState));
            }
            card.snapshot = snapshotFromJson(object.value(QStringLiteral("Snapshot")));
            card.z = intField(object, "Z", 0);
            card.excluded = object.value(QStringLiteral("Excluded")).toBool(false);
            if (!writeBackFromJson(object.value(QStringLiteral("WriteBack")), &card.writeBack,
                                   error)) {
                return BoardDocument{};
            }
            document.cards.append(card);
        }
    }

    const QJsonValue linksValue = root.value(QStringLiteral("Links"));
    if (linksValue.isArray()) {
        for (const QJsonValue &value : linksValue.toArray()) {
            if (!value.isObject()) {
                return fail(QStringLiteral("Links 里有一项不是对象"));
            }
            const QJsonObject object = value.toObject();
            BoardLink link;
            link.id = stringField(object, "Id");
            link.from = stringField(object, "From");
            link.to = stringField(object, "To");
            if (link.id.isEmpty() || link.from.isEmpty() || link.to.isEmpty()) {
                return fail(QStringLiteral("连线缺少 Id/From/To"));
            }
            const QString kind = stringField(object, "Kind");
            if (!kind.isEmpty() && !boardLinkKindFromName(kind, &link.kind)) {
                return fail(QStringLiteral("未知的连线类型: %1").arg(kind));
            }
            link.text = stringField(object, "Text").trimmed();
            link.showText = object.value(QStringLiteral("ShowText")).toBool(true);
            link.presetId = stringField(object, "PresetId");
            const QString color = stringField(object, "Color");
            if (!color.isEmpty()) {
                const QColor parsed(color);
                // 颜色写坏不拖垮整块板：按“未设置”回退到类型默认色。
                if (parsed.isValid()) {
                    link.color = parsed.name(QColor::HexRgb);
                }
            }
            link.width = qBound(kBoardLinkMinWidth,
                                doubleField(object, "Width", kBoardLinkDefaultWidth),
                                kBoardLinkMaxWidth);
            link.bidirectional = object.value(QStringLiteral("Bidirectional")).toBool(false);
            const QString shape = stringField(object, "Shape");
            if (!shape.isEmpty() && !boardLinkShapeFromName(shape, &link.shape)) {
                return fail(QStringLiteral("未知的连线形状: %1").arg(shape));
            }
            link.bend = QPointF(doubleField(object, "BendX", 0.0),
                                doubleField(object, "BendY", 0.0));
            if (link.shape != BoardLinkShape::Manual) {
                link.bend = QPointF();
            }
            // 端点不在了的连线直接丢掉：板文件可以比卡片旧（卡片被手工删过），
            // 一条悬空连线不值得让整块板读不出来。
            if (!cardIds.contains(link.from) || !cardIds.contains(link.to)) {
                continue;
            }
            document.links.append(link);
        }
    }

    if (error != nullptr) error->clear();
    return document;
}

} // namespace jiwei
