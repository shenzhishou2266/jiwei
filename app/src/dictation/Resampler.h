// 采集格式 → 引擎要的 16 kHz / 单声道 / int16（票 04）。
//
// 设备不一定支持 16k；用它的首选格式采，再在这里降采样。判定是纯的（喂字节、出字节），
// 所以不接麦克风也能钉住：已经是 16k 单声道时原样返回；多声道先平均；其余线性插值。
#pragma once

#include <QByteArray>

namespace jiwei
{
namespace dictation
{

/// 把一段 int16 PCM 转成 16 kHz / 单声道 / int16。
///
/// `inputRate` 是设备实际采样率，`channels` 是设备实际声道数；空/非法输入返回空。
QByteArray resampleTo16k(const QByteArray &pcm, int inputRate, int channels);

} // namespace dictation
} // namespace jiwei
