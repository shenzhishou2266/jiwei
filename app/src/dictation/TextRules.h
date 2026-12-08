// 听写文本的**连接与空白**（票 05）：只做这两件事，不改字。
//
// 引擎已经给了标点与阿拉伯数字（`use_itn=1`）；这里**不**补句号、不删口头语、不繁简转换、
// 不把数字改回汉字、不做同音纠错、不插换行。判错都是"看起来像 AI 改写了用户的话"，
// 所以全部收成纯函数，一张表钉住。
#pragma once

#include <QString>
#include <QStringList>

namespace jiwei
{
namespace dictation
{
namespace text_rules
{

/// 清洗一段引擎输出：换行/制表符 → 空格、连续空白折成一个、首尾 trim。
/// **纯标点 / 空** → 空串（这一段落不进正文）。
QString cleanSegment(const QString &raw);

/// 把一段接在前一段后面（一次听写内部的多个识别段）。
///
/// - 重复/冲突标点折叠：`。。` 留一个、`，。` 留句号、`。，` 去掉逗号；
/// - 段首多余的逗号类标点去掉；
/// - **不插空格、不插换行**（中文/英文都直接接，模型自己给的空格保留）。
QString joinSegments(const QString &left, const QString &right);
QString joinSegments(const QStringList &segments);

/// 听写结果插到正文锚点时要插的那一段（**返回值只是插入内容**，不是整篇正文）。
///
/// `left` = 光标前的正文，`right` = 光标后的正文。规则：
/// - 拉丁/数字 ↔ 拉丁/数字、两侧都不是空白 → 补**一个**空格；
/// - 汉字 ↔ 拉丁/数字 → 不补（保留用户原话的排法）；
/// - 任一侧是标点 → 不补；插入点已有空白 → 不重复添加；
/// - 左边界是句末标点、结果以逗号类开头 → 去掉那个逗号；
/// - 不改字、不补句号、不插换行。
QString insertionFor(const QString &left, const QString &dictation, const QString &right);

} // namespace text_rules
} // namespace dictation
} // namespace jiwei
