// 模型文件的完整性校验（C2）：**一遍流式读**，纯函数，可以跑在工作线程上。
//
// 为什么单独一个 module：下载器安装前、设置页将来的“检查模型”、探针问的是同一个问题——
// “这几个文件是不是期望的那几个字节”。它只回答它，不碰网络、不碰界面、不碰下载状态。
//
// 形状：
//   - 调用方给一份**校验目标**（名字、实际路径、期望大小、期望 sha256）；
//   - 这里逐个文件流式算哈希，返回**逐文件结果**，坏的项带一句人话；
//   - `cancel` 非空时每读 1 MB 看一次，取消后不再开始下一个文件，也不把“取消”当成坏文件。
//
// 它**不**决定“坏了之后删哪个文件、装不装”：那是下载器的收尾。把这两件事分开，
// “一遍、在工作线程”这条才能只靠几 KB 的夹具测住，不必碰几百 MB 的模型。
#pragma once

#include <QString>
#include <QVector>

#include <atomic>

namespace jiwei
{
namespace dictation
{

/// 一个待校验文件。`expectedBytes = 0` = 不比大小；`expectedSha256` 空 = 不比哈希。
struct VerifyTarget
{
    QString name;             // 报告与错误文案里用的名字（manifest / 文件名）
    QString path;             // 实际读的那个文件（下载中的 .part，或安装后的文件）
    qint64 expectedBytes = 0;
    QString expectedSha256;
};

/// 一个文件的结果。`path` 原样带回，调用方要删坏文件时不必再拼一次。
struct VerifyFileResult
{
    QString name;
    QString path;
    bool ok = false;
    QString error;
};

struct VerifyResult
{
    QVector<VerifyFileResult> files;
    /// 中途被取消：结果不完整，**不是**“文件都坏了”。
    bool cancelled = false;

    bool ok() const;
    /// 第一个失败项的那句话（取消时为空）。
    QString firstError() const;
};

/// 逐文件校验。纯函数：只读 `targets` 里的路径，不碰 Qt 对象、不碰时钟。
VerifyResult verifyFiles(const QVector<VerifyTarget> &targets,
                         const std::atomic_bool *cancel = nullptr);

} // namespace dictation
} // namespace jiwei
