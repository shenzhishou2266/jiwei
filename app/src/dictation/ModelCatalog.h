// 语音模型目录（C1）：**有哪些模型**、默认的 ASR 是哪一个、按 id 查。
//
// 它只回答目录问题，不碰磁盘、不碰下载、不碰推理：
//   - `models()`：已知的全部模型（现在是 SenseVoice 一条；以后加了第二条就长在这里）；
//   - `defaultAsrModel()`：听写用的默认模型；
//   - `modelById()`：设置/探针按 id 找。
//
// 模型“放哪、什么状态、怎么下载”仍由 ModelStore / ModelDownloader 回答；识别器按
// `ModelSpec.family` 组配置、按 `ModelFileRole` 取文件。加第二个 sherpa 模型 = 加一条
// spec + 识别器里的一支 family；加 TTS = 加一条 kind=Tts 的 spec + 自己的合成接缝，
// 共用这里的目录与交付，不共用 `transcribe`。
#pragma once

#include "dictation/ModelStore.h"

#include <QVector>

namespace jiwei
{
namespace dictation
{

/// 已知的全部模型。顺序就是设置页以后展示的顺序（默认项不一定排第一）。
const QVector<ModelSpec> &models();

/// 听写（ASR）的默认模型：第一个 `kind == Asr && isDefault`，否则第一个 ASR。
/// 目录必须至少有一条 ASR；没有时退回 `senseVoiceSmall()`（编译期就有的那一条）。
const ModelSpec &defaultAsrModel();

/// 按 id 找；没有 → nullptr。
const ModelSpec *modelById(const QString &id);

} // namespace dictation
} // namespace jiwei
