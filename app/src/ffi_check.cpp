// FFI 链路自检（控制台）：成功返回 0，失败返回 1。
// M3：额外验证历史 Preserve 格式数据的加载 → 校验 → 保存新版格式 → 重载全链路。
#include <cstdio>
#include <filesystem>
#include <string>

#include "jiwei_ffi.h"

namespace
{
// 与历史数据实际输出同构的样例（$id/$values 包装、枚举为整数、时间带偏移、$ref 父引用）。
const char *kLegacyGoalsJson = R"({
  "$id": "1",
  "$values": [
    {
      "$id": "2", "Id": "goal-a", "Title": "示例目标", "Description": null,
      "ProcessAnalysis": null, "ResultFeedback": null, "Status": 0, "Type": 1,
      "Children": { "$id": "3", "$values": [
        { "$id": "4", "Id": "goal-b", "Title": "子目标B", "Description": null,
          "ProcessAnalysis": null, "ResultFeedback": null, "Status": 0, "Type": 0,
          "Children": { "$id": "5", "$values": [] }, "Parent": { "$ref": "2" },
          "CreatedAt": "2026-05-28T01:30:25.5457556+08:00", "CompletedAt": null,
          "FailedAt": null, "PendingAt": null,
          "StatusHistory": { "$id": "6", "$values": [ { "$id": "7", "Status": 0, "Timestamp": "2026-05-28T01:30:25.5474768+08:00", "IsFinalCompletion": false } ] },
          "UpdatedAt": "2026-05-28T09:00:00.0000000+08:00",
          "Timeline": { "$id": "8", "$values": [] },
          "TotalElapsedSeconds": 1500, "RecurringCompletionCount": 0 } ] },
      "Parent": null,
      "CreatedAt": "2026-05-28T01:30:25.0000000+08:00", "CompletedAt": null,
      "FailedAt": null, "PendingAt": null,
      "StatusHistory": { "$id": "11", "$values": [] },
      "UpdatedAt": "2026-05-28T10:00:00.0000000+08:00",
      "Timeline": { "$id": "12", "$values": [] },
      "TotalElapsedSeconds": 100, "RecurringCompletionCount": 2
    }
  ]
})";

int fail(const char *step)
{
    std::fprintf(stderr, "FFI check FAILED at: %s", step);
    if (const char *error = jiwei_last_error(); error != nullptr && error[0] != '\0') {
        std::fprintf(stderr, " (%s)", error);
    }
    std::fprintf(stderr, "\n");
    return 1;
}
} // namespace

int main()
{
    std::printf("%s\n", jiwei_version());
    if (jiwei_add(2, 3) != 5) {
        return fail("jiwei_add");
    }

    // 数据层链路：历史数据格式 → 加载 → 校验 → 保存新版格式 → 重载
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "jiwei-ffi-check";
    fs::create_directories(tempDir);
    const std::string srcPath = (tempDir / "goals-legacy.json").string();
    const std::string outPath = (tempDir / "goals-new.json").string();
    if (FILE *file = std::fopen(srcPath.c_str(), "wb")) {
        std::fputs(kLegacyGoalsJson, file);
        std::fclose(file);
    } else {
        return fail("写样例文件");
    }

    jiwei_goals_handle *goals = jiwei_goals_load(srcPath.c_str());
    if (goals == nullptr) {
        return fail("jiwei_goals_load");
    }
    if (jiwei_goals_count(goals) != 1) {
        return fail("count");
    }

    char *title = jiwei_goals_root_title(goals, 0);
    if (title == nullptr) {
        return fail("root_title");
    }
    std::printf("root title: %s\n", title);
    const bool titleOk = std::string(title) == "示例目标";
    jiwei_string_free(title);
    if (!titleOk) {
        return fail("root_title 内容");
    }
    if (jiwei_goals_total_elapsed_seconds(goals, 0) != 100) {
        return fail("累计秒数");
    }

    if (jiwei_goals_save(goals, outPath.c_str()) != 1) {
        return fail("save");
    }
    jiwei_goals_free(goals);

    jiwei_goals_handle *reloaded = jiwei_goals_load(outPath.c_str());
    if (reloaded == nullptr) {
        return fail("reload");
    }
    const int count = jiwei_goals_count(reloaded);
    const int elapsed = jiwei_goals_total_elapsed_seconds(reloaded, 0);
    jiwei_goals_free(reloaded);
    if (count != 1 || elapsed != 100) {
        return fail("reload 内容");
    }

    // 窄查询（自加载）：单目标时长（含子孙累计）与标题，不存在返回 0/NULL
    int32_t narrowElapsed = 0;
    int32_t narrowWithChildren = 0;
    if (jiwei_goal_durations(srcPath.c_str(), "goal-a", &narrowElapsed, &narrowWithChildren) != 1
        || narrowElapsed != 100 || narrowWithChildren != 1600) {
        return fail("jiwei_goal_durations（根目标应含子孙累计 100+1500）");
    }
    if (jiwei_goal_durations(srcPath.c_str(), "goal-b", &narrowElapsed, &narrowWithChildren) != 1
        || narrowElapsed != 1500 || narrowWithChildren != 1500) {
        return fail("jiwei_goal_durations 子目标");
    }
    char *narrowTitle = jiwei_goal_title(srcPath.c_str(), "goal-b");
    if (narrowTitle == nullptr || std::string(narrowTitle) != "子目标B") {
        return fail("jiwei_goal_title");
    }
    jiwei_string_free(narrowTitle);
    if (jiwei_goal_title(srcPath.c_str(), "no-such-goal") != nullptr) {
        return fail("jiwei_goal_title 不存在的目标应返回 NULL");
    }
    std::printf("goal narrow queries: OK\n");

    // 呈现文案：时长三种口径中的短/长（分解口径与测试在核心层，这里验证接缝）
    {
        const auto text = [](char *raw) {
            std::string value = raw != nullptr ? raw : "";
            jiwei_string_free(raw);
            return value;
        };
        if (text(jiwei_format_duration_short(31'536'000 + 2 * 86'400)) != "1y 2d"
            || !text(jiwei_format_duration_short(0)).empty()
            || text(jiwei_format_duration_long(3'661)) != "1h 1m 1s"
            || text(jiwei_format_duration_long(0)) != "0s") {
            return fail("时长文案（短/长）");
        }
    }
    std::printf("duration text: OK\n");

    std::printf("历史数据兼容 + 保存/重载: OK\n");
    return 0;
}
