//! 旧版 JSON 引用保留（Preserve）格式的**读侧**兼容层。
//!
//! 旧版以 Preserve 模式序列化，输出形如：
//!
//! ```json
//! {
//!   "$id": "1",
//!   "$values": [ { "$id": "2", "Children": { "$id": "3", "$values": [] }, "Parent": null } ]
//! }
//! ```
//!
//! 读取（[`normalize`]）规则：
//! - `{"$id":..,"$values":[..]}` 整体替换为其 `$values` 数组（递归归一化）；
//! - 对象上的 `$id` 键移除；
//! - `{"$ref":..}` 保留原样：它只出现在旧版 `Parent` 引用下，而本模型不建模
//!   `Parent` 字段，serde 会把未知字段整体忽略。
//!
//! 该转换是幂等的：对已是普通 JSON 的数据无任何影响。写侧**不再生成** Preserve 形状
//! （ADR-0028 解绑、ADR-0078 落地），这里只负责让旧文件继续读得进来。

use serde_json::Value;

pub fn normalize(value: &mut Value)
{
    match value {
        Value::Object(map) => {
            if let Some(mut values) = map.remove("$values") {
                normalize(&mut values);
                *value = values;
                return;
            }
            map.remove("$id");
            for (_, child) in map.iter_mut() {
                normalize(child);
            }
        }
        Value::Array(items) => {
            for item in items.iter_mut() {
                normalize(item);
            }
        }
        _ => {}
    }
}

#[cfg(test)]
mod tests
{
    use super::*;
    use serde_json::json;

    #[test]
    fn unwraps_values_wrapper()
    {
        let mut v = json!({
            "$id": "1",
            "$values": [
                { "$id": "2", "Title": "A", "Children": { "$id": "3", "$values": [] } }
            ]
        });
        normalize(&mut v);
        assert_eq!(v, json!([{ "Title": "A", "Children": [] }]));
    }

    #[test]
    fn strips_id_keys()
    {
        let mut v = json!({ "$id": "2", "Title": "A" });
        normalize(&mut v);
        assert_eq!(v, json!({ "Title": "A" }));
    }

    #[test]
    fn leaves_ref_untouched()
    {
        let mut v = json!({ "Parent": { "$ref": "2" } });
        normalize(&mut v);
        assert_eq!(v, json!({ "Parent": { "$ref": "2" } }));
    }

    #[test]
    fn idempotent_on_plain_json()
    {
        let mut v = json!({ "Title": "A", "Items": [1, 2, 3] });
        let before = v.clone();
        normalize(&mut v);
        normalize(&mut v);
        assert_eq!(v, before);
    }

    #[test]
    fn handles_nested_values_in_values()
    {
        let mut v = json!({
            "$id": "1",
            "$values": [
                { "$id": "2", "Timeline": { "$id": "3", "$values": [
                    { "$id": "4", "ImagePathList": { "$id": "5", "$values": ["images/a.png"] } }
                ] } }
            ]
        });
        normalize(&mut v);
        assert_eq!(
            v,
            json!([{ "Timeline": [ { "ImagePathList": ["images/a.png"] } ] }])
        );
    }
}
