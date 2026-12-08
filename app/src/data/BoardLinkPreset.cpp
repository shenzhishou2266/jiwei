#include "data/BoardLinkPreset.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

namespace jiwei
{

namespace
{

QString stringField(const QJsonObject &object, const char *key)
{
    return object.value(QLatin1String(key)).toString();
}

QJsonObject presetToJson(const BoardLinkPreset &preset)
{
    QJsonObject object;
    object.insert(QStringLiteral("Id"), preset.id);
    object.insert(QStringLiteral("Text"), preset.text);
    object.insert(QStringLiteral("Color"), preset.color);
    object.insert(QStringLiteral("Width"), preset.width);
    object.insert(QStringLiteral("Shape"), boardLinkShapeName(preset.shape));
    object.insert(QStringLiteral("Kind"), boardLinkKindName(preset.kind));
    if (!preset.showText) {
        object.insert(QStringLiteral("ShowText"), false);
    }
    object.insert(QStringLiteral("DefaultColor"),
                  preset.defaultColor.isEmpty() ? preset.color : preset.defaultColor);
    object.insert(QStringLiteral("DefaultWidth"), preset.defaultWidth);
    object.insert(QStringLiteral("DefaultShape"),
                  boardLinkShapeName(preset.defaultShape));
    object.insert(QStringLiteral("DefaultKind"),
                  boardLinkKindName(preset.defaultKind));
    if (!preset.defaultShowText) {
        object.insert(QStringLiteral("DefaultShowText"), false);
    }
    if (preset.builtIn) {
        object.insert(QStringLiteral("BuiltIn"), true);
    }
    return object;
}

bool presetFromJson(const QJsonValue &value, BoardLinkPreset *out, QString *error)
{
    if (!value.isObject()) {
        if (error != nullptr) *error = QStringLiteral("预设列表里有一项不是对象");
        return false;
    }
    const QJsonObject object = value.toObject();
    BoardLinkPreset preset;
    preset.id = stringField(object, "Id");
    preset.text = stringField(object, "Text").trimmed();
    if (preset.text.isEmpty()) {
        if (error != nullptr) *error = QStringLiteral("预设缺少文本");
        return false;
    }
    const QString kind = stringField(object, "Kind");
    if (!kind.isEmpty() && !boardLinkKindFromName(kind, &preset.kind)) {
        if (error != nullptr) *error = QStringLiteral("未知的预设类型: %1").arg(kind);
        return false;
    }
    const QString shape = stringField(object, "Shape");
    if (!shape.isEmpty() && !boardLinkShapeFromName(shape, &preset.shape)) {
        if (error != nullptr) *error = QStringLiteral("未知的预设形状: %1").arg(shape);
        return false;
    }
    const QString color = stringField(object, "Color");
    if (!color.isEmpty()) {
        const QColor parsed(color);
        // 坏颜色按“未设置”回退到类型色，不拖垮整份预设。
        if (parsed.isValid()) {
            preset.color = parsed.name(QColor::HexRgb);
        }
    }
    if (preset.color.isEmpty()) {
        preset.color = boardLinkKindColorHex(preset.kind);
    }
    preset.width = qBound(kBoardLinkMinWidth,
                          object.value(QStringLiteral("Width")).toDouble(kBoardLinkDefaultWidth),
                          kBoardLinkMaxWidth);
    preset.showText = object.value(QStringLiteral("ShowText")).toBool(true);
    preset.builtIn = object.value(QStringLiteral("BuiltIn")).toBool(false);

    const QString defaultColor = stringField(object, "DefaultColor");
    if (!defaultColor.isEmpty()) {
        const QColor parsed(defaultColor);
        if (parsed.isValid()) {
            preset.defaultColor = parsed.name(QColor::HexRgb);
        }
    }
    preset.defaultWidth = qBound(
        kBoardLinkMinWidth,
        object.value(QStringLiteral("DefaultWidth")).toDouble(preset.width),
        kBoardLinkMaxWidth);
    preset.defaultShape = preset.shape;
    const QString defaultShape = stringField(object, "DefaultShape");
    if (!defaultShape.isEmpty()
        && !boardLinkShapeFromName(defaultShape, &preset.defaultShape)) {
        preset.defaultShape = preset.shape;
    }
    preset.defaultKind = preset.kind;
    const QString defaultKind = stringField(object, "DefaultKind");
    if (!defaultKind.isEmpty()
        && !boardLinkKindFromName(defaultKind, &preset.defaultKind)) {
        preset.defaultKind = preset.kind;
    }
    preset.defaultShowText = object.value(QStringLiteral("DefaultShowText"))
                                 .toBool(preset.showText);
    if (preset.defaultColor.isEmpty()) {
        // 旧预设文件没有初始默认值：默认预设回到出厂值，自定义预设把当前值当作默认。
        bool foundFactory = false;
        if (preset.builtIn) {
            for (const BoardLinkPreset &factory : defaultBoardLinkPresets()) {
                if (factory.id == preset.id) {
                    preset.defaultColor = factory.defaultColor;
                    preset.defaultWidth = factory.defaultWidth;
                    preset.defaultShape = factory.defaultShape;
                    preset.defaultKind = factory.defaultKind;
                    preset.defaultShowText = factory.defaultShowText;
                    foundFactory = true;
                    break;
                }
            }
        }
        if (!foundFactory) {
            preset.defaultColor = preset.color;
            preset.defaultWidth = preset.width;
            preset.defaultShape = preset.shape;
            preset.defaultKind = preset.kind;
            preset.defaultShowText = preset.showText;
        }
    }
    *out = preset;
    return true;
}

} // namespace

QString boardLinkKindColorHex(BoardLinkKind kind)
{
    switch (kind) {
    case BoardLinkKind::Supports: return QStringLiteral("#10b981");
    case BoardLinkKind::Refutes: return QStringLiteral("#ef4444");
    case BoardLinkKind::Causes: return QStringLiteral("#f59e0b");
    case BoardLinkKind::Related: return QStringLiteral("#9ca3af");
    }
    return QStringLiteral("#9ca3af");
}

QVector<BoardLinkPreset> defaultBoardLinkPresets()
{
    // 顺序与右栏的预设行一致：常规 / 支持 / 反驳 / 相关 / 导致。
    const auto make = [](const QString &id, const QString &text, BoardLinkKind kind) {
        BoardLinkPreset preset;
        preset.id = id;
        preset.text = text;
        preset.kind = kind;
        preset.color = boardLinkKindColorHex(kind);
        preset.width = kBoardLinkDefaultWidth;
        preset.shape = BoardLinkShape::Curve;
        preset.showText = true;
        preset.defaultColor = preset.color;
        preset.defaultWidth = preset.width;
        preset.defaultShape = preset.shape;
        preset.defaultKind = preset.kind;
        preset.defaultShowText = preset.showText;
        preset.builtIn = true;
        return preset;
    };
    BoardLinkPreset normal;
    normal.id = QStringLiteral("preset-normal");
    normal.text = QStringLiteral("常规");
    normal.kind = BoardLinkKind::Supports;
    normal.color = QStringLiteral("#9ca3af");
    normal.width = kBoardLinkDefaultWidth;
    normal.shape = BoardLinkShape::Curve;
    normal.showText = false;
    normal.defaultColor = normal.color;
    normal.defaultWidth = normal.width;
    normal.defaultShape = normal.shape;
    normal.defaultKind = normal.kind;
    normal.defaultShowText = normal.showText;
    normal.builtIn = true;
    return {
        normal,
        make(QStringLiteral("preset-supports"), QStringLiteral("支持"), BoardLinkKind::Supports),
        make(QStringLiteral("preset-refutes"), QStringLiteral("反驳"), BoardLinkKind::Refutes),
        make(QStringLiteral("preset-related"), QStringLiteral("相关"), BoardLinkKind::Related),
        make(QStringLiteral("preset-causes"), QStringLiteral("导致"), BoardLinkKind::Causes),
    };
}

BoardLinkPresetLoadResult loadBoardLinkPresets(const QString &filePath)
{
    BoardLinkPresetLoadResult result;
    result.presets = defaultBoardLinkPresets();

    QFile file(filePath);
    if (!file.exists()) {
        return result;
    }
    result.found = true;
    if (!file.open(QIODevice::ReadOnly)) {
        result.ok = false;
        result.error = QStringLiteral("读不了连线预设：%1").arg(file.errorString());
        return result;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        result.ok = false;
        result.error = QStringLiteral("连线预设不是合法 JSON");
        return result;
    }
    const QJsonObject root = document.object();
    const int version = root.value(QStringLiteral("Version")).toInt(1);
    if (version > 1) {
        result.ok = false;
        result.error = QStringLiteral("连线预设版本 %1 太新").arg(version);
        return result;
    }
    const QJsonValue presetsValue = root.value(QStringLiteral("Presets"));
    if (!presetsValue.isArray()) {
        result.ok = false;
        result.error = QStringLiteral("连线预设缺少 Presets");
        return result;
    }

    QVector<BoardLinkPreset> presets;
    QString error;
    for (const QJsonValue &value : presetsValue.toArray()) {
        BoardLinkPreset preset;
        if (!presetFromJson(value, &preset, &error)) {
            result.ok = false;
            result.error = error;
            return result;
        }
        presets.append(preset);
    }

    // 四个默认预设丢了就补回来：删文件/旧文件都不该让默认文本消失。
    // 老版本里用户手写的同名标签（例如「常规」）直接认领默认预设的身份，避免出现两份同名标签。
    for (const BoardLinkPreset &fallback : defaultBoardLinkPresets()) {
        int foundIndex = -1;
        for (int i = 0; i < presets.size(); ++i) {
            if (presets.at(i).id == fallback.id) {
                foundIndex = i;
                break;
            }
        }
        if (foundIndex < 0) {
            for (int i = 0; i < presets.size(); ++i) {
                if (presets.at(i).text == fallback.text) {
                    foundIndex = i;
                    break;
                }
            }
            if (foundIndex >= 0) {
                BoardLinkPreset &adopted = presets[foundIndex];
                adopted.id = fallback.id;
                adopted.builtIn = true;
                if (fallback.id == QStringLiteral("preset-normal")) {
                    adopted.showText = false;
                    adopted.defaultShowText = false;
                }
            }
        }
        if (foundIndex < 0) {
            presets.append(fallback);
        } else if (fallback.id == QStringLiteral("preset-normal")) {
            // 「常规」按定义永远不显示文本；旧文件缺字段也纠正回来。
            presets[foundIndex].showText = false;
            presets[foundIndex].defaultShowText = false;
        }
    }
    result.presets = presets;
    return result;
}

bool saveBoardLinkPresets(const QString &filePath, const QVector<BoardLinkPreset> &presets,
                          QString *error)
{
    if (filePath.isEmpty()) {
        if (error != nullptr) *error = QStringLiteral("没有预设文件路径");
        return false;
    }
    QDir().mkpath(QFileInfo(filePath).absolutePath());

    QJsonArray array;
    for (const BoardLinkPreset &preset : presets) {
        array.append(presetToJson(preset));
    }
    QJsonObject root;
    root.insert(QStringLiteral("Version"), 1);
    root.insert(QStringLiteral("Presets"), array);

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) *error = QStringLiteral("写不了连线预设：%1").arg(file.errorString());
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error != nullptr) *error = QStringLiteral("写不了连线预设：%1").arg(file.errorString());
        return false;
    }
    if (error != nullptr) error->clear();
    return true;
}

} // namespace jiwei
