// Settings registry — mirrors app/services/settings_registry.py.
#include "settings_registry.h"

#include "sql_util.h"

namespace aims::settings {
namespace {

const std::vector<SettingDef> &defs() {
    static const std::vector<SettingDef> kDefs = [] {
        std::vector<SettingDef> d;
        auto ret = [&](const char *key, const char *group, const char *label,
                       const char *label_en, const char *type, nlohmann::json def,
                       std::optional<int64_t> mn, std::optional<int64_t> mx,
                       const char *unit, const char *help, const char *consumer,
                       std::optional<std::vector<std::string>> choices = std::nullopt,
                       bool restart = false) {
            SettingDef s;
            s.key = key;
            s.group = group;
            s.label = label;
            s.label_en = label_en;
            s.type = type;
            s.def = def;
            s.min_v = mn;
            s.max_v = mx;
            s.unit = unit;
            s.help = help;
            s.consumer = consumer;
            s.choices = choices;
            s.restart_required = restart;
            d.push_back(s);
        };
        // Metadata below is copied verbatim from
        // app/services/settings_registry.py (labels, help, consumer,
        // restart_required=False everywhere — no Python def sets it True).
        const char *kRetentionHelp =
            "超过保留期的记录由每日保留清理删除；改短前可先在高级设置里预览影响行数。";
        ret("data_retention_days", "retention", "测量读数保留天数", "Measurement retention",
            "int", 365, 1, 3650, "天", kRetentionHelp, "retention.run_retention",
            std::nullopt, false);
        ret("audit_log_retention_days", "retention", "审计日志保留天数",
            "Audit log retention", "int", 730, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("snapshot_retention_days", "retention", "看板快照保留天数",
            "Dashboard snapshot retention", "int", 180, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("sync_log_retention_days", "retention", "外部同步日志保留天数",
            "External sync log retention", "int", 180, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("acquisition_event_retention_days", "retention", "采集事件保留天数",
            "Acquisition event retention", "int", 365, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("login_failure_retention_days", "retention", "登录失败记录保留天数",
            "Login failure retention", "int", 30, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("ingest_log_retention_days", "retention", "网关入库记录保留天数",
            "Gateway ingest log retention", "int", 30, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("maintenance_window_retention_days", "retention", "维护窗口记录保留天数",
            "Maintenance window retention", "int", 730, 1, 3650, "天", kRetentionHelp,
            "retention.run_retention", std::nullopt, false);
        ret("ingest.live_window_minutes", "ingest", "实时数据判定窗口",
            "Live-data window", "int", 15, 1, 10080, "分钟",
            "一批读数里最新一条也早于这么多分钟，就按断线补传处理（不判时间戳过旧、"
            "不关通讯中断报警、不把离线设备置在线）。对应 config.INGEST_LIVE_WINDOW_MINUTES 的运行时覆盖。",
            "communication.gateway_ingest", std::nullopt, false);
        ret("ui.refresh_interval", "ui", "自动刷新间隔", "Auto refresh interval",
            "int", 60, 5, 3600, "秒", "前端页面自动刷新的间隔秒数。",
            "frontend", std::nullopt, false);
        ret("ui.api_endpoint", "ui", "API 端点", "API endpoint", "str", "", std::nullopt,
            std::nullopt, "", "前端调用后端的地址；留空表示与页面同源。",
            "frontend", std::nullopt, false);
        ret("download.mirror_mode", "download", "下载镜像模式", "Download mirror mode",
            "choice", "mirror_first", std::nullopt, std::nullopt, "",
            "模型/核心包/引擎下载时先试谁：mirror_first（镜像优先，国内推荐）、auto（官方源优先，失败切镜像）、primary_only（仅官方源）。改完立即生效，下次下载起用。",
            "app.services.download_mirrors",
            std::vector<std::string>{"auto", "mirror_first", "primary_only"}, false);
        ret("download.ghproxy_base", "download", "GitHub 镜像代理地址",
            "GitHub mirror proxy base", "str", "https://ghproxy.cn", std::nullopt,
            std::nullopt, "",
            "GitHub 发布/文件下载走的代理前缀（格式：{代理}/{原始地址}，如 https://ghproxy.cn/https://github.com/…）。默认值 https://ghproxy.cn。",
            "app.services.download_mirrors", std::nullopt, false);
        ret("download.hf_mirror_base", "download", "HuggingFace 镜像地址",
            "HuggingFace mirror base", "str", "https://hf-mirror.com", std::nullopt,
            std::nullopt, "",
            "HuggingFace 模型下载的镜像站（与官方同站同路径）。默认值 https://hf-mirror.com。",
            "app.services.download_mirrors", std::nullopt, false);
        return d;
    }();
    return kDefs;
}

}  // namespace

const std::vector<SettingDef> &registry() { return defs(); }

const SettingDef *find_def(const std::string &key) {
    for (const auto &d : defs())
        if (d.key == key) return &d;
    return nullptr;
}

std::string validate_value(const SettingDef &def, const nlohmann::json &value) {
    if (def.type == "int") {
        if (!value.is_number_integer() && !value.is_number_unsigned())
            return "必须是整数。";
        int64_t v = value.get<int64_t>();
        if (def.min_v && v < *def.min_v)
            return "不能小于 " + std::to_string(*def.min_v) + "。";
        if (def.max_v && v > *def.max_v)
            return "不能大于 " + std::to_string(*def.max_v) + "。";
        return "";
    }
    if (def.type == "choice") {
        if (!value.is_string()) return "必须是字符串。";
        std::string s = value.get<std::string>();
        if (def.choices) {
            for (const auto &c : *def.choices)
                if (c == s) return "";
            return "必须是以下之一：" + [&] {
                std::string out;
                for (size_t i = 0; i < def.choices->size(); ++i) {
                    if (i) out += "、";
                    out += (*def.choices)[i];
                }
                return out;
            }();
        }
        return "";
    }
    if (def.type == "str") {
        if (!value.is_string()) return "必须是字符串。";
        return "";
    }
    return "";
}

void validate_many(const nlohmann::json &values,
                   std::vector<std::pair<std::string, std::string>> &errors,
                   std::vector<std::string> &ignored) {
    errors.clear();
    ignored.clear();
    if (!values.is_object()) return;
    for (auto it = values.begin(); it != values.end(); ++it) {
        const SettingDef *def = find_def(it.key());
        if (!def) {
            ignored.push_back(it.key());
            continue;
        }
        std::string e = validate_value(*def, it.value());
        if (!e.empty()) errors.emplace_back(it.key(), e);
    }
}

nlohmann::json effective_values(const nlohmann::json &stored) {
    nlohmann::json out = nlohmann::json::object();
    for (const auto &d : defs()) {
        auto it = stored.find(d.key);
        if (it != stored.end() && validate_value(d, *it).empty())
            out[d.key] = *it;
        else
            out[d.key] = d.def;
    }
    return out;
}

std::vector<GroupInfo> groups() {
    return {
        {"retention", "数据保留", "Data retention"},
        {"ingest", "数据采集", "Data ingest"},
        {"ui", "界面", "User interface"},
        {"download", "下载镜像", "Download mirrors"},
    };
}

}  // namespace aims::settings
