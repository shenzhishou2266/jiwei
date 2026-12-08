//! 附件的**来源**与清理策略（ADR-0032）。
//!
//! 来源不写成字段，由**路径形状**推出：数据目录内的相对路径 = 自产，绝对路径 = 引用。
//! **判不准时按引用处理**——判错的两种后果不对称：猜成引用最多留个孤儿文件，猜成自产会去删
//! 用户自己的文件。
//!
//! 这个模块与 [`crate::sessions`] 同一性质：它们是**策略**而不是读写。住在 `storage` 里会让
//! 它的职责漂移（`storage` 只管文件的读与写），所以与"删目标善后"一样单独成一个模块。
//!
//! 判据只有这一份实现：Rust 侧的清理、FFI 边界（删除条目交回"要清哪些文件"）与 C++ 界面的
//! 确认框，问的都是 [`source_of`]。

use std::collections::HashSet;
use std::path::Path;

use crate::model::{Attachment, Goal};

/// 附件的来源（GLOSSARY 的**附件来源**），两种。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AttachmentSource
{
    /// 应用自己产出的文件（导入的图片、应用内录的语音）：落在数据目录里，记的是相对路径。
    /// 已无人引用时**可以**清掉。
    SelfProduced,
    /// 只记原路径的文件，住在数据目录之外（视频、挑来的音频、其它文件）：**永远不删**，
    /// 条目删了也不删，因为磁盘上那是用户自己的文件。判不准来源的也归这一侧。
    Referenced,
}

/// 数据目录内**自产附件的落点**（规格 §4）：图片在 `images/`，录音在 `recordings/`。
///
/// 清理只扫这两处——数据目录里还住着 goals.json / sessions.json / settings.json 这些
/// **不是附件**的文件，扫整个数据目录会把它们一起当垃圾清掉。
const SELF_PRODUCED_DIRS: [&str; 2] = ["images", "recordings"];

/// 路径 → 来源。**这是唯一的判据**（清理、FFI 交回的"要清哪些文件"、界面的确认框都问它）。
///
/// 判不准（空路径、盘符相对、爬出数据目录的相对路径……）一律 [`AttachmentSource::Referenced`]。
pub fn source_of(path: &str) -> AttachmentSource
{
    let path = path.trim();
    if path.is_empty() || is_absolute_shape(path) || escapes_the_data_dir(path) {
        return AttachmentSource::Referenced;
    }
    AttachmentSource::SelfProduced
}

/// 这个路径的文件是不是应用自己产出的（= 应用可以删）。[`source_of`] 的布尔形态。
pub fn is_self_produced(path: &str) -> bool
{
    source_of(path) == AttachmentSource::SelfProduced
}

/// 从条目里摘下来的这些附件里，**应用可以删、而且删了不会伤到别人**的那些
/// ——交回给调用方（界面）的"要清哪些文件"就是它。
///
/// 两条判据缺一不可：
///   1. **自产**：引用型是用户自己的文件，永远不删；
///   2. **整棵树里再也没有别的附件指着同一个位置**：删除条目 A 时，同一条 `images/x.png` 可能
///      还被条目 B 引着（手写数据、或复制出来的两条）。清理那一步（[`cleanup_unreferenced`]）
///      看的是整棵树，交回给界面的清单必须按同一个口径算——否则界面照单去删，就把 B 的文件删了。
///
/// 同一个位置只说一次（调用方删的是**文件**，不是"项"）。
pub fn cleanable_files(goals: &[Goal], data_dir: &Path, removed: &[Attachment]) -> Vec<Attachment>
{
    let used = used_locations(goals, data_dir);

    let mut reported = HashSet::new();
    removed
        .iter()
        .filter(|attachment| is_self_produced(&attachment.path))
        .filter(|attachment| {
            let location = location_of(data_dir, &attachment.path);
            !used.contains(&location) && reported.insert(location)
        })
        .cloned()
        .collect()
}

/// 两个附件路径是不是**同一个位置**（分隔符、`.` / `..`、大小写都不敏感；纯词法、不碰磁盘）。
///
/// 用来判"这个文件还有没有人要"：手写的数据里 `images\a.png` 与 `images/a.png` 是同一个文件
/// （历史数据输出的就是反斜杠），只比字符串就会把还被引用着的文件当成没人要。
pub fn same_location(a: &str, b: &str) -> bool
{
    location_key(a) == location_key(b)
}

/// 清理数据目录里**已无人引用**的自产附件文件（对应旧的 `cleanup_unused_images`）。
///
/// 判据从"是不是 PNG"换成了"**来源 + 类别**"（ADR-0032）：`images/` 与 `recordings/` 下的
/// 文件，凡是没有被任何目标（整棵树）的附件引用的，就是应用自己产出、又已经没人要的，清掉。
/// **引用型附件不进这个范围**——它们的文件住在数据目录之外，这里根本不去看。
///
/// 比较用的是**归一化的位置**（[`location_of`]），所以"引用型"这个身份不是唯一的保护：
/// 一个绝对路径（或爬出去又绕回来的相对路径）**指回这两个目录**时也算"有人要"，不会被清。
/// 只按相对/绝对判就会把这种文件当孤儿删掉——那是"不该删的删了"，静默的数据丢失。
///
/// 代价（明确接受）：这两个目录是应用自己的地盘，用户往里手放的文件也会被当孤儿清掉。
/// 换来的是"图片与录音同一条规则"，不必为每种扩展名各写一套。
///
/// **什么时候调**（ADR-0083）：**不是每次保存**。写只写；这一步在"这次真的删了东西"
/// （删目标 / 删条目交回的清单之外还有孤儿）与启动维护时做一次——它要 `read_dir` 并给
/// 每个文件一次 `stat`，代价跟着媒体库大小走，不该挂在一次编辑上。
///
/// 返回删掉的文件数（0 = 没有孤儿）。
pub fn cleanup_unreferenced(goals: &[Goal], data_dir: &Path) -> usize
{
    let used = used_locations(goals, data_dir);
    let mut removed = 0;

    for dir in SELF_PRODUCED_DIRS {
        let Ok(entries) = std::fs::read_dir(data_dir.join(dir)) else {
            continue; // 这个落点还不存在：没有可清的
        };
        for entry in entries.flatten() {
            let path = entry.path();
            if !path.is_file() {
                continue;
            }
            if !used.contains(&location_key(&path.to_string_lossy())) {
                if std::fs::remove_file(&path).is_ok() {
                    removed += 1;
                }
            }
        }
    }
    removed
}

/// 整棵树里**被引用的文件位置**（归一化的位置）。全部附件都算，不分来源：这里问的是
/// "这个位置还有没有人要"，而引用型一样算有人要。清理与"要清哪些文件"共用这一份。
fn used_locations(goals: &[Goal], data_dir: &Path) -> HashSet<String>
{
    let mut used = HashSet::new();
    let mut all = Vec::new();
    for goal in goals {
        goal.collect_all(&mut all); // 树遍历只有 model.rs 那一份（ADR-0004）
    }
    for goal in all {
        for entry in &goal.timeline {
            for attachment in &entry.attachments {
                used.insert(location_of(data_dir, &attachment.path));
            }
        }
    }
    used
}

/// 附件路径 → **它指向的位置**（比较用的键）。
///
/// 自产的相对路径按**当前**数据目录解析——数据目录一换，自产附件就全成了丢失附件，正是这个
/// 解析的结果（ADR-0032 的代价那一条）。绝对路径原样归一化。**纯词法、不碰磁盘**：文件不存在
/// 也能算出"这个位置"，而清理要问的正是位置。
fn location_of(data_dir: &Path, path: &str) -> String
{
    let unified = path.replace('\\', "/");
    if is_absolute_shape(&unified) {
        return location_key(&unified);
    }
    let base = data_dir.to_string_lossy().replace('\\', "/");
    location_key(&format!("{base}/{unified}"))
}

/// 这个形状是不是**指向数据目录之外**（或者判不准）：盘符开头、根开头（含 UNC）。
///
/// `pub`：界面问的是同一个问题（"附件在磁盘上的真实位置"怎么拼——绝对路径原样用、相对路径
/// 相对**数据目录**解析，见 FFI 的 `jiwei_attachment_is_absolute_path`）。注意它与
/// [`source_of`] **不是同一个判据**：`../outside/x.png` 的形状是相对的（要拼数据目录才找得到），
/// 但它的**来源**是引用（不删）——"文件在哪"与"应用能不能删"是两件事。
pub fn is_absolute_shape(path: &str) -> bool
{
    let bytes = path.as_bytes();
    // 盘符开头：`C:\...` 与 `C:/...`。`C:relative` 这种盘符相对形式同样判不准，一起归引用。
    if bytes.len() >= 2 && bytes[1] == b':' && bytes[0].is_ascii_alphabetic() {
        return true;
    }
    // 根开头：`\foo`（当前盘根）、`/foo`、`\\server\share`（UNC）。
    path.starts_with('\\') || path.starts_with('/')
}

/// 路径的比较键：分隔符统一成 `/`、消解 `.` 与 `..`、大小写折平（Windows 上同一个目录不因
/// 大小写而不同）。`..` 就地消解是为了"爬出去又绕回来"的路径（`images/../images/x.png`）
/// 也能与真实位置对上。
fn location_key(path: &str) -> String
{
    let unified = path.replace('\\', "/");
    let (prefix, rest) = match unified.split_once(':') {
        Some((drive, rest)) if drive.len() == 1 && drive.chars().all(|c| c.is_ascii_alphabetic()) => {
            (format!("{}:", drive.to_ascii_lowercase()), rest.to_string())
        }
        _ => (String::new(), unified),
    };
    let rooted = rest.starts_with('/');
    let mut parts: Vec<&str> = Vec::new();
    for component in rest.split('/') {
        match component {
            "" | "." => {}
            ".." => {
                // 能退就退；退到根外（相对路径）时留着，免得两个不同的位置归一成同一个
                if parts.last().is_some_and(|last| *last != "..") {
                    parts.pop();
                } else if !rooted && prefix.is_empty() {
                    parts.push("..");
                }
            }
            other => parts.push(other),
        }
    }
    let joined = parts.join("/");
    let head = format!("{prefix}{}", if rooted { "/" } else { "" });
    format!("{head}{joined}").to_lowercase()
}

/// 这个相对路径会**爬出数据目录**吗（`../x`、`images/../../x`）。
fn escapes_the_data_dir(path: &str) -> bool
{
    path.split(['\\', '/']).any(|component| component == "..")
}

#[cfg(test)]
mod tests
{
    use super::*;
    use crate::model::{AttachmentKind, TimelineEntry, TimelineEntryType};

    fn temp_dir(tag: &str) -> std::path::PathBuf
    {
        let dir = std::env::temp_dir().join(format!("jiwei-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn write_file(path: &Path)
    {
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent).unwrap();
        }
        std::fs::write(path, b"x").unwrap();
    }

    fn goal_with(id: &str, attachments: Vec<Attachment>) -> Goal
    {
        let mut goal = Goal::default();
        goal.id = id.to_string();
        goal.timeline.push(TimelineEntry::new(
            crate::goals_ops::now(),
            "一条记录",
            TimelineEntryType::Record,
            attachments,
        ));
        goal
    }

    fn other(path: &str) -> Attachment
    {
        Attachment {
            kind: AttachmentKind::Other,
            path: path.to_string(),
        }
    }

    fn voice(path: &str) -> Attachment
    {
        Attachment {
            kind: AttachmentKind::Voice,
            path: path.to_string(),
        }
    }

    /// 来源由**路径形状**推出，判不准的一律按引用（ADR-0032）。
    #[test]
    fn source_is_decided_by_the_shape_of_the_path()
    {
        // 数据目录内的相对路径（含反斜杠、`./` 前缀、重复分隔符）→ 自产
        for self_produced in [
            "images/a.png",
            "images\\a.png",
            "recordings/v.m4a",
            "./images/a.png",
            "images//a.png",
        ] {
            assert_eq!(
                source_of(self_produced),
                AttachmentSource::SelfProduced,
                "`{self_produced}` 应当判成自产"
            );
        }

        // 绝对路径、根开头、爬出数据目录、空与判不准 → 引用
        for referenced in [
            "C:\\图片\\a.png",
            "D:/图片/a.png",
            "C:relative.png",
            "\\\\server\\share\\a.png",
            "\\rooted.png",
            "/rooted.png",
            "../outside/a.png",
            "images/../../a.png",
            "",
            "   ",
        ] {
            assert_eq!(
                source_of(referenced),
                AttachmentSource::Referenced,
                "`{referenced}` 应当按引用处理"
            );
        }
    }

    /// **形状**（"文件在哪"）与**来源**（"应用能不能删"）是两个判据，别把它们混成一个。
    /// 界面拼"附件在磁盘上的真实位置"用的是这一条：绝对形状原样用、其余相对数据目录解析。
    #[test]
    fn absolute_shape_is_about_where_the_file_is_not_about_deletability()
    {
        for absolute in [
            "C:\\图片\\a.png",
            "D:/图片/a.png",
            "C:relative.png", // 盘符相对：判不准，按"数据目录之外"处理
            "\\\\server\\share\\a.png",
            "\\rooted.png",
            "/rooted.png",
        ] {
            assert!(is_absolute_shape(absolute), "`{absolute}` 是绝对形状");
        }

        for relative in ["images/a.png", "images\\a.png", "../outside/a.png", "", "   "] {
            assert!(!is_absolute_shape(relative), "`{relative}` 是相对形状（相对数据目录解析）");
        }

        // 这一对是这次分开的理由：形状是相对的（要拼数据目录），来源却是引用（不删）。
        assert!(!is_absolute_shape("../outside/a.png"));
        assert_eq!(source_of("../outside/a.png"), AttachmentSource::Referenced);
    }

    /// **保存只写**：不顺手扫媒体目录（ADR-0083）。清扫是显式的一步——调用方在
    /// “这次真的删了东西”（删目标 / 删条目）或启动维护时做一次。
    ///
    /// 这一条错了是**静默的慢**：每次保存都 `read_dir` + 每个文件一次 `stat`，代价跟着
    /// 媒体库大小走（实测 2000 个文件约 64ms），而一次编辑本来只需要写 JSON。
    #[test]
    fn saving_goals_does_not_sweep_the_media_dirs()
    {
        let dir = temp_dir("attach-save-only");
        let data_dir = dir.join("data");
        write_file(&data_dir.join("images/orphan.png"));

        crate::storage::save_goals(&data_dir.join("goals.json"), &[]).expect("保存应成功");
        assert!(
            data_dir.join("images/orphan.png").exists(),
            "保存只写；清扫是显式的（ADR-0083）"
        );

        // 清扫单独调：它才是干这件事的那一步，并交回删了几个文件。
        let removed = cleanup_unreferenced(&[], &data_dir);
        assert_eq!(removed, 1);
        assert!(!data_dir.join("images/orphan.png").exists());
    }

    /// 保存之后，**自产且无人引用**的图片与录音都被清掉；还被引用的两个都留着。
    #[test]
    fn cleanup_removes_only_self_produced_files_nobody_references()
    {
        let dir = temp_dir("attach-cleanup");
        let data_dir = dir.join("data");
        write_file(&data_dir.join("images/a.png")); // 被引用
        write_file(&data_dir.join("images/orphan.png")); // 没人引用
        write_file(&data_dir.join("recordings/kept.m4a")); // 被引用
        write_file(&data_dir.join("recordings/orphan.m4a")); // 没人引用

        let goals = vec![goal_with(
            "g1",
            vec![Attachment::image("images/a.png"), voice("recordings/kept.m4a")],
        )];
        let removed = cleanup_unreferenced(&goals, &data_dir);
        assert_eq!(removed, 2, "两张没人引用的自产附件应当被清");

        assert!(data_dir.join("images/a.png").exists(), "还被引用的图片不该被清");
        assert!(data_dir.join("recordings/kept.m4a").exists(), "还被引用的录音不该被清");
        assert!(!data_dir.join("images/orphan.png").exists(), "无人引用的图片应当被清");
        assert!(!data_dir.join("recordings/orphan.m4a").exists(), "无人引用的录音应当被清");
    }

    /// 引用型的原文件住在数据目录之外：清理**碰不到它**，即使一个条目都不再引用它。
    #[test]
    fn cleanup_never_touches_a_file_referenced_by_an_absolute_path()
    {
        let dir = temp_dir("attach-absolute");
        let data_dir = dir.join("data");
        let movie = dir.join("outside/movie.mp4");
        write_file(&movie);
        let movie_path = movie.to_string_lossy().into_owned();

        // 数据目录里另有一个没人引用的自产图片：它该被清——两条路不能混在一起
        write_file(&data_dir.join("images/orphan.png"));

        let goals = vec![goal_with("g1", vec![other(&movie_path)])];
        cleanup_unreferenced(&goals, &data_dir);

        assert_eq!(source_of(&movie_path), AttachmentSource::Referenced);
        assert!(movie.exists(), "用绝对路径引用的文件永远不删");
        assert!(!data_dir.join("images/orphan.png").exists(), "同一次清理里自产的孤儿仍要清");
    }

    /// 判不准来源的（相对路径，但会爬出数据目录）按引用处理：**不清**。
    #[test]
    fn cleanup_leaves_a_file_whose_source_cannot_be_decided()
    {
        let dir = temp_dir("attach-unknown");
        let data_dir = dir.join("data");
        let secret = dir.join("outside/secret.png");
        write_file(&secret);

        let goals = vec![goal_with("g1", vec![Attachment::image("../outside/secret.png")])];
        cleanup_unreferenced(&goals, &data_dir);

        assert_eq!(source_of("../outside/secret.png"), AttachmentSource::Referenced);
        assert!(secret.exists(), "判不准的一侧要倒向'不删'");
    }

    /// **指回数据目录的引用型路径**（绝对路径 / 爬出去又绕回来）也算"有人要"：
    /// 清理问的是"这个位置还有没有人要"，不是"这条附件是不是自产"。
    #[test]
    fn cleanup_keeps_a_file_referenced_by_a_path_that_points_back_into_the_data_dir()
    {
        let dir = temp_dir("attach-points-back");
        let data_dir = dir.join("data");
        write_file(&data_dir.join("images/by-absolute.png"));
        write_file(&data_dir.join("images/by-round-trip.png"));

        let absolute = data_dir.join("images/by-absolute.png").to_string_lossy().into_owned();
        let goals = vec![goal_with(
            "g1",
            vec![
                // 绝对路径（判成引用型），但指的就是数据目录里那个文件
                Attachment::image(&absolute),
                // 相对路径、爬出去又绕回来（判成引用型），同样指着数据目录里那个文件
                Attachment::image("images/../images/by-round-trip.png"),
            ],
        )];
        cleanup_unreferenced(&goals, &data_dir);

        assert_eq!(source_of(&absolute), AttachmentSource::Referenced);
        assert_eq!(
            source_of("images/../images/by-round-trip.png"),
            AttachmentSource::Referenced
        );
        assert!(data_dir.join("images/by-absolute.png").exists(), "被绝对路径指着的文件不该清");
        assert!(
            data_dir.join("images/by-round-trip.png").exists(),
            "绕回来指着同一个文件的路径也算有人要"
        );
    }

    /// 清理只扫自产的两个落点：数据目录里别的文件（笔记、数据文件本身）不是垃圾。
    #[test]
    fn cleanup_only_scans_the_self_produced_dirs()
    {
        let dir = temp_dir("attach-datadir");
        let data_dir = dir.join("data");
        write_file(&data_dir.join("notes.txt"));
        write_file(&data_dir.join("sessions.json"));
        write_file(&data_dir.join("images/orphan.png"));

        cleanup_unreferenced(&[], &data_dir);

        assert!(data_dir.join("notes.txt").exists(), "数据目录根下的文件不是附件，不能清");
        assert!(data_dir.join("sessions.json").exists());
        assert!(!data_dir.join("images/orphan.png").exists());
    }

    /// 交回给调用方的"要清哪些文件" = **自产 + 整棵树里没人再指着它**（删除条目与移除附件
    /// 共用这一条）。
    #[test]
    fn cleanable_is_self_produced_files_that_nobody_else_still_references()
    {
        let dir = temp_dir("attach-cleanable");
        let data_dir = dir.join("data");
        let removed = vec![
            Attachment::image("images/gone.png"),          // 没人再要 → 可清
            voice("recordings/gone.m4a"),                  // 同上，类别不影响
            Attachment::image("images/shared.png"),        // 另一条还挂着 → 不能清
            other("D:/x.pdf"),                             // 引用型 → 永远不删
            Attachment::image("../outside/secret.png"),    // 判不准 → 按引用
            Attachment::image("images/gone.png"),          // 重复项：同一个文件只说一次
        ];
        // 摘掉之后**整棵树**里还留着的那条（它引着 shared.png）
        let remaining = vec![goal_with("g2", vec![Attachment::image("images/shared.png")])];

        assert_eq!(
            cleanable_files(&remaining, &data_dir, &removed),
            vec![Attachment::image("images/gone.png"), voice("recordings/gone.m4a")]
        );
    }

    /// "同一个位置"按归一化比：反斜杠、`.`、`..`、大小写都不影响。
    #[test]
    fn same_location_ignores_the_shape_of_the_path()
    {
        assert!(same_location("images/a.png", "images\\a.png"));
        assert!(same_location("images/a.png", "./images/a.png"));
        assert!(same_location("images/a.png", "images/../images/a.png"));
        assert!(same_location("images/a.png", "IMAGES/A.PNG"));
        assert!(!same_location("images/a.png", "images/b.png"));
        assert!(!same_location("images/a.png", "recordings/a.png"));
    }
}
