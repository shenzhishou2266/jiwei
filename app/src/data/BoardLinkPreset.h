// 分析板连线的文本 / 颜色 / 粗细 / 形状预设。
//
// 预设是**应用级**的：四个默认文本（支持 / 反驳 / 相关 / 导致）开局带各自的关系色，
// 用户可以把它们改成别的颜色 / 线型 / 粗细，也可以点「＋」新增自己的文本预设。
// 这里只管值、JSON 与默认值；落盘位置由窗口决定（settings.json 旁边的一份小 JSON）。
#pragma once

#include <QString>
#include <QVector>

#include "data/BoardModel.h"

namespace jiwei
{

struct BoardLinkPreset
{
    QString id;
    QString text;
    /// `#RRGGBB`；空 = 回退到 `kind` 的关系色。
    QString color;
    qreal width = kBoardLinkDefaultWidth;
    BoardLinkShape shape = BoardLinkShape::Curve;
    /// 默认文本对应的关系类型；自定义预设用 `Supports`（实线、普通箭头）。
    BoardLinkKind kind = BoardLinkKind::Supports;
    /// 应用这个标签时，线是否显示文本。「常规」预设为 false（只要线、不要文字）。
    bool showText = true;
    /// 初始默认设置：第一次创建/出厂时的颜色、粗细、线型、kind 与显示文本。
    /// 「恢复默认设置」只回到这里，不影响当前用过的值；改名也不改这些默认值。
    QString defaultColor;
    qreal defaultWidth = kBoardLinkDefaultWidth;
    BoardLinkShape defaultShape = BoardLinkShape::Curve;
    BoardLinkKind defaultKind = BoardLinkKind::Supports;
    bool defaultShowText = true;
    /// 默认预设不能被删，但可以改文本 / 颜色 / 线型 / 粗细。
    bool builtIn = false;
};

inline bool operator==(const BoardLinkPreset &left, const BoardLinkPreset &right)
{
    return left.id == right.id && left.text == right.text && left.color == right.color
        && left.width == right.width && left.shape == right.shape
        && left.kind == right.kind && left.showText == right.showText
        && left.defaultColor == right.defaultColor
        && left.defaultWidth == right.defaultWidth && left.defaultShape == right.defaultShape
        && left.defaultKind == right.defaultKind
        && left.defaultShowText == right.defaultShowText && left.builtIn == right.builtIn;
}

inline bool operator!=(const BoardLinkPreset &left, const BoardLinkPreset &right)
{
    return !(left == right);
}

/// 四个默认文本预设（支持绿 / 反驳红 / 相关灰虚 / 导致橙），外加第一个「常规」。
QVector<BoardLinkPreset> defaultBoardLinkPresets();

/// 某个类型在**没有自选色**时的默认色（与 BoardLinkItem 的画法同一套值）。
QString boardLinkKindColorHex(BoardLinkKind kind);

struct BoardLinkPresetLoadResult
{
    bool ok = true;
    bool found = false;
    QString error;
    QVector<BoardLinkPreset> presets;
};

/// 读 `<filePath>`；文件不存在时返回四个默认预设（不是错误）。
/// 文件读坏时 `ok=false`、`presets` 仍是默认值，调用方可以提示但不要把板打不开。
BoardLinkPresetLoadResult loadBoardLinkPresets(const QString &filePath);

/// 原子写整份预设列表；为空时也写一份合法的空列表。
bool saveBoardLinkPresets(const QString &filePath, const QVector<BoardLinkPreset> &presets,
                          QString *error = nullptr);

} // namespace jiwei
