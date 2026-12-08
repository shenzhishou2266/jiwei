# 积微 (jiwei)

番茄钟 / 目标追踪桌面应用。Qt C++ 前端 + Rust 核心（C ABI FFI 静态链接），数据保存在本机。

数据格式以本应用为准，不承担与其它客户端互读的兼容承诺。核心里的 `format.rs` /
`preserve.rs` 只用于读取历史 JSON 形状；写侧自 ADR-0078 起只写普通 JSON。历史数据要不要
永远读得进来，尚未决定。

## 从哪读起

| 想知道 | 读 |
| --- | --- |
| 某个概念叫什么、不叫什么 | [GLOSSARY.md](GLOSSARY.md)（唯一的词汇源） |
| 为什么这样定、当时否掉了什么 | [docs/adr/](docs/adr/)（先看[索引](docs/adr/README.md)：编号、状态、取代关系） |
| 某个功能怎么用、为什么这样设计 | [docs/features/](docs/features/)（一个特性一页） |
| 怎么验、命令与判据 | [docs/verification/](docs/verification/) |
| 怎么构建、怎么跑测试、有哪些自检 | [README.md](README.md) |
| 名字：积微 / jiwei 的易漏点 | [docs/naming/README.md](docs/naming/README.md) |
| 当前规模（测试目标 / 探针 / 源码） | [docs/status.md](docs/status.md)（脚本生成） |
| 仓库里每个文件 / 目录是做什么的 | [docs/project-files.md](docs/project-files.md) |

## 这份文件做什么

它只回答"这是什么项目、从哪读起"。词汇只在 `GLOSSARY.md` 维护；实现决定写在 ADR 里；
一段口径为什么可测，写在对应模块的文件头与测试注释里。

## 不放在文档里的东西

- 构建目录、打包产物与运行时数据：本地生成，不入库；
- 一次性诊断转储与补丁：留在本地工作目录，不随文档发布；
- 已发布版本的用户说明以下载包里的《使用说明》和 README 为准。
