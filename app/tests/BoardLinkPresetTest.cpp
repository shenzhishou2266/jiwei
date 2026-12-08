#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "data/BoardLinkPreset.h"

using namespace jiwei;

namespace
{

QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QJsonObject();
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

void writeObject(const QString &path, const QJsonObject &object)
{
    QFile file(path);
    file.open(QIODevice::WriteOnly);
    file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
}

} // namespace

class BoardLinkPresetTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultsAreTheFourTextsInUserOrder()
    {
        const QVector<BoardLinkPreset> presets = defaultBoardLinkPresets();
        QCOMPARE(presets.size(), 5);
        QCOMPARE(presets.at(0).text, QStringLiteral("常规"));
        QCOMPARE(presets.at(1).text, QStringLiteral("支持"));
        QCOMPARE(presets.at(2).text, QStringLiteral("反驳"));
        QCOMPARE(presets.at(3).text, QStringLiteral("相关"));
        QCOMPARE(presets.at(4).text, QStringLiteral("导致"));
        QCOMPARE(presets.at(0).color, QStringLiteral("#9ca3af"));
        QCOMPARE(presets.at(0).kind, BoardLinkKind::Supports);
        QVERIFY(!presets.at(0).showText);
        QVERIFY(!presets.at(0).defaultShowText);
        for (int i = 1; i < presets.size(); ++i) {
            const BoardLinkPreset &preset = presets.at(i);
            QVERIFY(preset.builtIn);
            QVERIFY(!preset.id.isEmpty());
            QCOMPARE(preset.color, boardLinkKindColorHex(preset.kind));
            QCOMPARE(preset.shape, BoardLinkShape::Curve);
            QVERIFY(qAbs(preset.width - kBoardLinkDefaultWidth) < 0.001);
            QVERIFY(preset.showText);
            QCOMPARE(preset.defaultColor, preset.color);
            QCOMPARE(preset.defaultShape, preset.shape);
            QCOMPARE(preset.defaultKind, preset.kind);
            QCOMPARE(preset.defaultShowText, preset.showText);
            QVERIFY(qAbs(preset.defaultWidth - preset.width) < 0.001);
        }
        // 相关仍是灰虚线那一档；支持/反驳/导致各自有默认色。
        QCOMPARE(presets.at(3).kind, BoardLinkKind::Related);
        QCOMPARE(presets.at(3).color, QStringLiteral("#9ca3af"));
    }

    void missingFileReturnsDefaults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const BoardLinkPresetLoadResult loaded =
            loadBoardLinkPresets(dir.filePath(QStringLiteral("none.json")));
        QVERIFY(loaded.ok);
        QVERIFY(!loaded.found);
        QCOMPARE(loaded.presets.size(), 5);
    }

    void roundTripsCustomPresets()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("presets.json"));
        QVector<BoardLinkPreset> presets = defaultBoardLinkPresets();
        BoardLinkPreset custom;
        custom.id = QStringLiteral("custom-1");
        custom.text = QStringLiteral("因为");
        custom.color = QStringLiteral("#3b82f6");
        custom.width = 5.0;
        custom.shape = BoardLinkShape::Manual;
        custom.kind = BoardLinkKind::Supports;
        custom.defaultColor = custom.color;
        custom.defaultWidth = custom.width;
        custom.defaultShape = custom.shape;
        custom.defaultKind = custom.kind;
        presets.append(custom);

        QString error;
        QVERIFY2(saveBoardLinkPresets(path, presets, &error), qPrintable(error));
        const BoardLinkPresetLoadResult loaded = loadBoardLinkPresets(path);
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        QVERIFY(loaded.found);
        QCOMPARE(loaded.presets.size(), presets.size());
        for (int i = 0; i < presets.size(); ++i) {
            QCOMPARE(loaded.presets.at(i).id, presets.at(i).id);
            QCOMPARE(loaded.presets.at(i).text, presets.at(i).text);
            QCOMPARE(loaded.presets.at(i).color, presets.at(i).color);
            QVERIFY(qAbs(loaded.presets.at(i).width - presets.at(i).width) < 0.001);
            QCOMPARE(static_cast<int>(loaded.presets.at(i).shape),
                     static_cast<int>(presets.at(i).shape));
            QCOMPARE(static_cast<int>(loaded.presets.at(i).kind),
                     static_cast<int>(presets.at(i).kind));
            QCOMPARE(loaded.presets.at(i).defaultColor, presets.at(i).defaultColor);
            QCOMPARE(static_cast<int>(loaded.presets.at(i).defaultShape),
                     static_cast<int>(presets.at(i).defaultShape));
            QCOMPARE(static_cast<int>(loaded.presets.at(i).defaultKind),
                     static_cast<int>(presets.at(i).defaultKind));
            QCOMPARE(loaded.presets.at(i).showText, presets.at(i).showText);
            QCOMPARE(loaded.presets.at(i).defaultShowText, presets.at(i).defaultShowText);
            QVERIFY(qAbs(loaded.presets.at(i).defaultWidth - presets.at(i).defaultWidth)
                    < 0.001);
            QCOMPARE(loaded.presets.at(i).builtIn, presets.at(i).builtIn);
        }
    }

    void missingDefaultsAreRestored()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("presets.json"));
        BoardLinkPreset custom;
        custom.id = QStringLiteral("custom-1");
        custom.text = QStringLiteral("所以");
        custom.color = QStringLiteral("#123456");
        custom.kind = BoardLinkKind::Supports;
        QJsonObject root;
        root.insert(QStringLiteral("Version"), 1);
        root.insert(QStringLiteral("Presets"), QJsonArray{QJsonObject{
            {QStringLiteral("Id"), custom.id},
            {QStringLiteral("Text"), custom.text},
            {QStringLiteral("Color"), custom.color},
            {QStringLiteral("Width"), custom.width},
            {QStringLiteral("Shape"), boardLinkShapeName(custom.shape)},
            {QStringLiteral("Kind"), boardLinkKindName(custom.kind)},
        }});
        writeObject(path, root);

        const BoardLinkPresetLoadResult loaded = loadBoardLinkPresets(path);
        QVERIFY(loaded.ok);
        QCOMPARE(loaded.presets.size(), 6);
        bool foundCustom = false;
        bool foundSupport = false;
        for (const BoardLinkPreset &preset : loaded.presets) {
            foundCustom = foundCustom || preset.text == QStringLiteral("所以");
            foundSupport = foundSupport || preset.text == QStringLiteral("支持");
        }
        QVERIFY(foundCustom);
        QVERIFY(foundSupport);
    }

    void badInputFallsBackButReportsError()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("presets.json"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{not json");
        file.close();

        const BoardLinkPresetLoadResult badJson = loadBoardLinkPresets(path);
        QVERIFY(!badJson.ok);
        QCOMPARE(badJson.presets.size(), 5);

        QJsonObject root;
        root.insert(QStringLiteral("Version"), 1);
        root.insert(QStringLiteral("Presets"), QJsonArray{QJsonObject{
            {QStringLiteral("Id"), QStringLiteral("x")},
            {QStringLiteral("Text"), QStringLiteral("坏")},
            {QStringLiteral("Color"), QStringLiteral("not-a-color")},
            {QStringLiteral("Width"), 99.0},
            {QStringLiteral("Shape"), boardLinkShapeName(BoardLinkShape::Straight)},
            {QStringLiteral("Kind"), boardLinkKindName(BoardLinkKind::Refutes)},
        }});
        writeObject(path, root);
        const BoardLinkPresetLoadResult loaded = loadBoardLinkPresets(path);
        QVERIFY2(loaded.ok, qPrintable(loaded.error));
        // 坏颜色回退类型色；宽度夹到上限；缺的默认预设补回来。
        const BoardLinkPreset *custom = nullptr;
        for (const BoardLinkPreset &preset : loaded.presets) {
            if (preset.id == QStringLiteral("x")) {
                custom = &preset;
            }
        }
        QVERIFY(custom != nullptr);
        QCOMPARE(custom->color, QStringLiteral("#ef4444"));
        QVERIFY(qAbs(custom->width - kBoardLinkMaxWidth) < 0.001);
        QCOMPARE(loaded.presets.size(), 6);
    }
};

QTEST_APPLESS_MAIN(BoardLinkPresetTest)
#include "BoardLinkPresetTest.moc"
