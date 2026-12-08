// 报表查询的值对象：区间 + 加载日。
//
// 原先这三项被压进一个 `qint64` 缓存键（`reportCacheKey`）：
//   - `currentDate.toJulianDay() << 48` 超过 `2^63`，有符号左移是 UB；
//   - 加载日实际只剩低 16 位，且与 `start << 32` 的 48–53 位重叠，可能撞键；
//   - 同一个整数还兼作快照身份、窗口的渲染身份与 `0` 失败哨兵。
//
// 现在身份就是这个值本身：真实相等、真实哈希，失败由 `std::optional` 表达。
// `asOf` 由调用方注入（窗口用今天，测试用固定日期），门面不再自己读挂钟。
#pragma once

#include <QDate>
#include <QHashFunctions>

#include <cstddef>

namespace jiwei
{

struct ReportQuery
{
    QDate start;
    QDate end;
    /// 这次取数的"今天"：跨零点后同一区间必须重新取数，否则会一直显示昨天的数。
    QDate asOf;

    /// 区间完整且有序才算可查询。空 `QDate` 或 `start > end` 一律不查。
    bool isValid() const
    {
        return start.isValid() && end.isValid() && asOf.isValid() && start <= end;
    }

    bool operator==(const ReportQuery &other) const = default;
};

inline size_t qHash(const ReportQuery &query, size_t seed = 0)
{
    return qHashMulti(seed, query.start, query.end, query.asOf);
}

} // namespace jiwei
