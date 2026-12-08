// 分析板的独立存储：<dataPath>/boards/<goalId>.json。
//
// 板不是 goals.json 的一部分：挪一张卡不该让整棵目标树失效，也不该让目标页的写会话
// 跟着重写一遍。这里只管板文件本身——目录、原子写、上一版 .bak、删除。
//
// 读失败（坏 JSON、版本太新、枚举读不懂）返回 `ok=false` + `error`，**不返回半份数据**；
// 调用方应保留界面上已有的板，不要拿空文档覆盖。文件不存在不是错误：`found=false`，
// 文档只带 goalId，第一次打开就是空白板。
#pragma once

#include <QString>

#include "data/BoardModel.h"

namespace jiwei
{

struct BoardLoadResult
{
    bool ok = true;
    bool found = false;
    QString error;
    BoardDocument document;
};

/// 最近一次 `save()` 的拆账（候选 14）：只给探针/单测断言用，不参与保存决策。
struct BoardSaveStats
{
    qint64 totalMicros = 0;
    qint64 serializeMicros = 0;
    /// `toJson()` + `toJson(Indented)` 调了几次；一次真正变化的保存应为 1。
    int serializations = 0;
    /// 本次提交成功写了几份文件；no-op 保存为 0。
    int writes = 0;
    /// 内容没变、直接早退的次数（0/1）。
    int noops = 0;
    /// 本次序列化出来、准备写出的字节数（no-op 时也是这份候选字节的大小）。
    qint64 bytes = 0;
};

class BoardStore
{
public:
    explicit BoardStore(QString dataPath);

    /// 数据目录；空表示没有数据目录（读/写/删都会失败）。
    QString dataPath() const { return m_dataPath; }
    /// 运行时切换数据目录（板窗重载时用）：后续读/写/删都按新目录解析。
    void setDataPath(const QString &dataPath) { m_dataPath = dataPath; }
    /// <dataPath>/boards
    QString directory() const;
    /// <dataPath>/boards/<goalId>.json；goalId 不安全时返回空。
    QString filePath(const QString &goalId) const;

    /// 只允许字母/数字/下划线/连字符/点，且不允许 `..`。
    /// 目标 id 由核心生成（GUID / global-goal），这里只是不让一个坏 id 拼出目录外的路径。
    static bool isSafeGoalId(const QString &goalId);

    BoardLoadResult load(const QString &goalId) const;

    /// 写成功时把 document.updatedAt 推到现在；失败不动磁盘上的旧文件。
    bool save(BoardDocument &document, QString *error = nullptr) const;
    /// 最近一次 `save()` 的拆账；每次 save 入口重置。
    BoardSaveStats lastSaveStats() const { return m_lastSaveStats; }

    /// 删掉主文件和 .bak；文件本来就不在也算成功。
    bool remove(const QString &goalId, QString *error = nullptr) const;

private:
    QString m_dataPath;
    mutable BoardSaveStats m_lastSaveStats;
};

} // namespace jiwei
