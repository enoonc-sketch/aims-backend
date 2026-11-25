// Live-data context — see ai_context.h.
#include "ai_context.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "device_search.h"
#include "device_selection.h"
#include "util_time.h"

namespace aims::ctx {
namespace {

// EXCLUDED_FROM_ALARMS (app/services/data_quality.py): bad / calibrating /
// maintenance / comm_lost readings must not reach the LLM context.
const std::set<std::string> kExcludedQualities = {"bad", "calibrating", "maintenance",
                                                  "comm_lost"};
constexpr int kMaxList = 20;

const std::map<std::string, std::vector<std::string>> kKeywords = {
    {"devices", {"设备", "device", "分析仪", "analyzer"}},
    {"communication", {"通讯", "通信", "网关", "gateway", "communication"}},
    {"measurements", {"数据", "读数", "趋势", "曲线", "measurement", "trend", "分析", "analysis"}},
    {"maintenance", {"维护", "保养", "工单", "maintenance", "work order", "维修"}},
    {"assets", {"资产", "asset", "折旧", "depreciation"}},
    {"lab", {"实验室", "化验", "lab", "correlation", "比对"}},
    {"alarms", {"报警", "告警", "alarm", "故障", "fault"}},
};

std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool matches(const std::string &question, const std::string &section) {
    std::string q = lower_ascii(question);
    auto it = kKeywords.find(section);
    if (it == kKeywords.end()) return false;
    for (const auto &kw : it->second) {
        std::string k = lower_ascii(kw);
        if (q.find(k) != std::string::npos) return true;
    }
    return false;
}

struct DeviceRow {
    int64_t id = 0;
    std::string code, name, status;
    double health = 0;
    std::optional<std::string> location, protocol, ip;
    std::optional<int64_t> model_id;
};

std::optional<DeviceRow> get_device(db::Db &db, int64_t id) {
    auto row = db.query_one(
        "SELECT id, device_code, name, status, health_score, location, protocol, ip_address, "
        "model_id FROM devices WHERE id = ?",
        {std::to_string(id)});
    if (!row) return std::nullopt;
    DeviceRow d;
    d.id = (*row)[0] ? std::stoll(*(*row)[0]) : 0;
    d.code = (*row)[1].value_or("");
    d.name = (*row)[2].value_or("");
    d.status = (*row)[3].value_or("offline");
    d.health = (*row)[4] ? std::stod(*(*row)[4]) : 0;
    d.location = (*row)[5];
    d.protocol = (*row)[6];
    d.ip = (*row)[7];
    if ((*row)[8]) d.model_id = std::stoll(*(*row)[8]);
    return d;
}

std::optional<DeviceRow> find_mentioned_device(db::Db &db, const std::string &question) {
    std::string q = lower_ascii(question);
    auto rows = db.query(
        "SELECT id, device_code, name, status, health_score, location, protocol, ip_address, "
        "model_id FROM devices");
    std::vector<DeviceRow> devices;
    for (const auto &r : rows) {
        DeviceRow d;
        d.id = r[0] ? std::stoll(*r[0]) : 0;
        d.code = r[1].value_or("");
        d.name = r[2].value_or("");
        d.status = r[3].value_or("offline");
        d.health = r[4] ? std::stod(*r[4]) : 0;
        d.location = r[5];
        d.protocol = r[6];
        d.ip = r[7];
        if (r[8]) d.model_id = std::stoll(*r[8]);
        devices.push_back(d);
    }
    for (const auto &d : devices) {
        if (!d.code.empty() && q.find(lower_ascii(d.code)) != std::string::npos) return d;
    }
    for (const auto &d : devices) {
        if (!d.name.empty() && d.name.size() > 1 &&
            q.find(lower_ascii(d.name)) != std::string::npos)
            return d;
    }
    return std::nullopt;
}

std::string fmt4g(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4g", v);
    return buf;
}
std::string fmt2f(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return buf;
}
std::string fmt3f(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    return buf;
}

std::string overview(db::Db &db) {
    auto count = [&](const std::string &sql) {
        auto v = db.query_scalar(sql);
        return v ? std::stoll(*v) : 0;
    };
    int64_t total = count("SELECT COUNT(*) FROM devices");
    int64_t online = count("SELECT COUNT(*) FROM devices WHERE status='online'");
    int64_t fault = count("SELECT COUNT(*) FROM devices WHERE status='fault'");
    int64_t alarms = count("SELECT COUNT(*) FROM alarms WHERE status='active'");
    int64_t wo = count(
        "SELECT COUNT(*) FROM work_orders WHERE status IN ('open','in_progress')");
    return "平台概况：设备总数 " + std::to_string(total) + "，在线 " + std::to_string(online) +
           "，故障 " + std::to_string(fault) + "；活动报警 " + std::to_string(alarms) +
           " 条；未关闭工单 " + std::to_string(wo) + " 个。";
}

std::string device_section(db::Db &db, const std::optional<DeviceRow> &device) {
    if (device) {
        char hbuf[32];
        std::snprintf(hbuf, sizeof(hbuf), "%.1f", device->health);
        std::vector<std::string> lines;
        lines.push_back("设备详情 — " + device->code + "（" + device->name + "）：状态=" +
                        device->status + "，健康分=" + hbuf +
                        "，位置=" + device->location.value_or("未知") +
                        "，通讯协议=" + device->protocol.value_or("") +
                        "，IP=" + device->ip.value_or("无") + "。");
        auto tags = db.query(
            "SELECT c.component_name, c.unit, g.gateway_code FROM device_components c "
            "LEFT JOIN gateways g ON g.id = c.gateway_id WHERE c.device_id = ? ORDER BY c.id",
            {std::to_string(device->id)});
        if (!tags.empty()) {
            std::vector<std::string> tag_lines;
            for (size_t i = 0; i < tags.size() && static_cast<int>(i) < kMaxList; ++i) {
                const auto &t = tags[i];
                std::string gw = (t.size() > 2 && t[2] && !t[2]->empty())
                                     ? "，网关=" + *t[2]
                                     : "";
                tag_lines.push_back("  - " + t[0].value_or("") + "（单位=" +
                                    t[1].value_or("") + gw + "）");
            }
            std::string block = "关联TAG：\n";
            for (size_t i = 0; i < tag_lines.size(); ++i) {
                if (i) block += "\n";
                block += tag_lines[i];
            }
            lines.push_back(block);
        }
        auto asset = db.query_one(
            "SELECT asset_code, name, status FROM assets WHERE device_id = ? ORDER BY id LIMIT 1",
            {std::to_string(device->id)});
        if (asset)
            lines.push_back("关联资产：" + (*asset)[0].value_or("") + " " + (*asset)[1].value_or("") +
                            "，状态=" + (*asset)[2].value_or(""));
        if (device->model_id) {
            auto sops = db.query(
                "SELECT title FROM maintenance_sops WHERE device_model_id = ? ORDER BY id LIMIT 5",
                {std::to_string(*device->model_id)});
            if (!sops.empty()) {
                std::string block = "相关维护SOP：\n";
                for (size_t i = 0; i < sops.size(); ++i) {
                    if (i) block += "\n";
                    block += "  - " + sops[i][0].value_or("");
                }
                lines.push_back(block);
            }
        }
        std::string out;
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i) out += "\n";
            out += lines[i];
        }
        return out;
    }
    auto rows = db.query(
        "SELECT device_code, name, status, health_score FROM devices ORDER BY id LIMIT ?",
        {std::to_string(kMaxList)});
    if (rows.empty()) return "设备管理：当前没有任何设备记录。";
    std::vector<std::string> lines;
    for (const auto &r : rows) {
        char hbuf[32];
        std::snprintf(hbuf, sizeof(hbuf), "%.0f", r[3] ? std::stod(*r[3]) : 0);
        lines.push_back("- " + r[0].value_or("") + " " + r[1].value_or("") + "：" +
                        r[2].value_or("") + "，健康分" + hbuf);
    }
    std::string out = "设备列表（最多" + std::to_string(kMaxList) + "条）：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

std::string communication_section(db::Db &db) {
    auto rows = db.query(
        "SELECT gateway_code, name, status, protocol FROM gateways ORDER BY id LIMIT ?",
        {std::to_string(kMaxList)});
    if (rows.empty()) return "通讯管理：当前没有任何网关记录。";
    std::vector<std::string> lines;
    for (const auto &r : rows)
        lines.push_back("- " + r[0].value_or("") + " " + r[1].value_or("") + "：" +
                        r[2].value_or("") + "，协议=" + r[3].value_or(""));
    std::string out = "网关列表（最多" + std::to_string(kMaxList) + "条）：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

std::optional<std::string> measurement_section(db::Db &db,
                                               const std::optional<DeviceRow> &device) {
    if (!device) return std::nullopt;
    std::string since = util::format_db(util::add_seconds(util::now_utc(), -24 * 3600));
    std::string qual_in;
    {
        bool first = true;
        for (const auto &q : kExcludedQualities) {
            if (!first) qual_in += ",";
            qual_in += "'" + q + "'";
            first = false;
        }
    }
    auto rows = db.query(
        "SELECT component_name, value FROM measurements WHERE device_id = ? AND time >= ? "
        "AND quality NOT IN (" +
            qual_in + ") ORDER BY time",
        {std::to_string(device->id), since});
    if (rows.empty()) return "设备 " + device->code + " 最近24小时没有测量数据。";
    std::map<std::string, std::vector<double>> by_comp;
    std::vector<std::string> order;
    for (const auto &r : rows) {
        if (!r[0] || !r[1]) continue;
        double v = 0;
        try {
            v = std::stod(*r[1]);
        } catch (...) {
            continue;
        }
        if (!by_comp.count(*r[0])) order.push_back(*r[0]);
        by_comp[*r[0]].push_back(v);
    }
    std::vector<std::string> lines;
    for (size_t i = 0; i < order.size() && i < 15; ++i) {
        const auto &vals = by_comp[order[i]];
        double mn = *std::min_element(vals.begin(), vals.end());
        double mx = *std::max_element(vals.begin(), vals.end());
        double sum = 0;
        for (double v : vals) sum += v;
        lines.push_back("- " + order[i] + ": 最新=" + fmt4g(vals.back()) + ", 最小=" + fmt4g(mn) +
                        ", 最大=" + fmt4g(mx) + ", 平均=" + fmt4g(sum / vals.size()) +
                        ", 样本数=" + std::to_string(vals.size()));
    }
    std::string out = "设备 " + device->code + " 最近24小时各组分统计：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

std::string maintenance_section(db::Db &db, const std::optional<DeviceRow> &device) {
    std::string sql =
        "SELECT id, title, order_type, priority, status FROM work_orders "
        "WHERE status IN ('open','in_progress')";
    db::Params params;
    if (device) {
        sql += " AND device_id = ?";
        params.push_back(std::to_string(device->id));
    }
    sql += " ORDER BY created_at DESC LIMIT 15";
    auto rows = db.query(sql, params);
    if (rows.empty()) {
        std::string scope = device ? "（设备 " + device->code + "）" : "";
        return "维护管理：当前没有未关闭的工单" + scope + "。";
    }
    std::vector<std::string> lines;
    for (const auto &r : rows)
        lines.push_back("- #" + r[0].value_or("") + " " + r[1].value_or("") + "（类型=" +
                        r[2].value_or("") + "，优先级=" + r[3].value_or("") +
                        "，状态=" + r[4].value_or("") + "）");
    std::string out = "未关闭工单：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

std::string assets_section(db::Db &db, const std::optional<DeviceRow> &device) {
    std::string sql = "SELECT asset_code, name, status, current_value, purchase_value FROM assets";
    db::Params params;
    if (device) {
        sql += " WHERE device_id = ?";
        params.push_back(std::to_string(device->id));
    }
    sql += " ORDER BY id LIMIT ?";
    params.push_back(std::to_string(kMaxList));
    auto rows = db.query(sql, params);
    if (rows.empty()) return "资产管理：没有匹配的资产记录。";
    double total = 0;
    std::vector<std::string> lines;
    for (const auto &r : rows) {
        double cur = 0;
        if (r[3] && !r[3]->empty()) {
            try {
                cur = std::stod(*r[3]);
            } catch (...) {
            }
        } else if (r[4] && !r[4]->empty()) {
            try {
                cur = std::stod(*r[4]);
            } catch (...) {
            }
        }
        total += cur;
        double shown = 0;
        if (r[3] && !r[3]->empty()) {
            try {
                shown = std::stod(*r[3]);
            } catch (...) {
            }
        }
        lines.push_back("- " + r[0].value_or("") + " " + r[1].value_or("") + "：状态=" +
                        r[2].value_or("") + "，现值≈" + fmt2f(shown));
    }
    std::string out = "资产（共" + std::to_string(rows.size()) + "项，现值合计≈" + fmt2f(total) + "）：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

std::string lab_section(db::Db &db, const std::optional<DeviceRow> &device) {
    std::string sql =
        "SELECT component_name, r_squared, sample_count, mean_deviation FROM "
        "lab_correlation_results";
    db::Params params;
    if (device) {
        sql += " WHERE device_id = ?";
        params.push_back(std::to_string(device->id));
    }
    sql += " ORDER BY computed_at DESC LIMIT 10";
    auto rows = db.query(sql, params);
    if (rows.empty()) return "实验室：没有在线-化验比对/相关性结果。";
    std::vector<std::string> lines;
    for (const auto &r : rows) {
        double r2 = r[1] ? std::stod(*r[1]) : 0;
        double md = r[3] ? std::stod(*r[3]) : 0;
        lines.push_back("- " + r[0].value_or("") + ": R²=" + fmt3f(r2) +
                        ", 样本数=" + r[2].value_or("0") + ", 平均偏差=" + fmt4g(md));
    }
    std::string out = "实验室在线-化验比对结果：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

std::string alarms_section(db::Db &db, const std::optional<DeviceRow> &device) {
    std::string sql = "SELECT severity, message FROM alarms WHERE status='active'";
    db::Params params;
    if (device) {
        sql += " AND device_id = ?";
        params.push_back(std::to_string(device->id));
    }
    sql += " ORDER BY triggered_at DESC LIMIT 15";
    auto rows = db.query(sql, params);
    if (rows.empty()) return "当前没有活动报警。";
    std::vector<std::string> lines;
    for (const auto &r : rows)
        lines.push_back("- [" + r[0].value_or("") + "] " + r[1].value_or(""));
    std::string out = "活动报警：\n";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) out += "\n";
        out += lines[i];
    }
    return out;
}

}  // namespace

std::string gather_live_context(db::Db &db, const std::string &question,
                                std::optional<int64_t> device_id) {
    std::optional<DeviceRow> selected;
    if (device_id) selected = get_device(db, *device_id);
    std::optional<DeviceRow> device =
        selected ? selected : find_mentioned_device(db, question);

    std::vector<std::string> sections;
    std::set<std::string> added;
    sections.push_back(overview(db));
    auto add = [&](const std::string &name, const std::optional<std::string> &text) {
        if (text && !text->empty() && !added.count(name)) {
            added.insert(name);
            sections.push_back(*text);
        }
    };

    bool matched_any = false;
    if (matches(question, "devices")) {
        add("devices", device_section(db, device));
        matched_any = true;
    }
    if (matches(question, "communication")) {
        add("communication", communication_section(db));
        matched_any = true;
    }
    if (matches(question, "measurements")) {
        add("measurements", measurement_section(db, device));
        matched_any = true;
    }
    if (matches(question, "maintenance")) {
        add("maintenance", maintenance_section(db, device));
        matched_any = true;
    }
    if (matches(question, "assets")) {
        add("assets", assets_section(db, device));
        matched_any = true;
    }
    if (matches(question, "lab")) {
        add("lab", lab_section(db, device));
        matched_any = true;
    }
    if (matches(question, "alarms")) {
        add("alarms", alarms_section(db, device));
        matched_any = true;
    }

    if (device && !matched_any) {
        add("devices", device_section(db, device));
        add("measurements", measurement_section(db, device));
    }
    if (selected) {
        add("devices", device_section(db, selected));
        add("measurements", measurement_section(db, selected));
        add("alarms", alarms_section(db, selected));
        add("maintenance", maintenance_section(db, selected));
    }

    try {
        auto parsed = devsel::parse_query(question);
        bool wants_selection =
            devsel::has_selection_intent(question) &&
            (devsel::has_facets(parsed) || matches(question, "devices") ||
             question.find("型号") != std::string::npos ||
             lower_ascii(question).find("model") != std::string::npos);
        if (wants_selection) {
            auto [req, considered, ranked, models] = devsearch::select_devices_raw(db, question, 5);
            if (!ranked.empty() || !models.empty())
                add("selection", devsel::render_selection_text(req, considered, ranked, models));
        } else if (!device && (devsel::has_search_intent(question) || devsel::has_facets(parsed))) {
            auto [total, hits] = devsel::search(devsearch::load_profiles(db), parsed, 10);
            if (total > 0) add("search", devsel::render_search_text(parsed, total, hits));
        }
    } catch (...) {
        // Never let a device search/selection failure break the chat itself.
    }

    std::string out;
    for (size_t i = 0; i < sections.size(); ++i) {
        if (i) out += "\n\n";
        out += sections[i];
    }
    return out;
}

}  // namespace aims::ctx
