// Studio DB layer — see studio_data.h.
#include "studio_data.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "device_selection.h"
#include "lab_analysis.h"
#include "logger.h"
#include "rag.h"
#include "roi_analysis.h"
#include "ts_profiler.h"
#include "util_time.h"

namespace aims::studio {
namespace {

std::optional<std::string> col(const db::Row &r, size_t i) {
    return i < r.size() ? r[i] : std::nullopt;
}
nlohmann::json jcell(const std::optional<std::string> &v) {
    return v ? nlohmann::json(*v) : nlohmann::json(nullptr);
}
int64_t col_i64(const db::Row &r, size_t i, int64_t def = 0) {
    auto v = col(r, i);
    if (!v) return def;
    try {
        return std::stoll(*v);
    } catch (...) {
        return def;
    }
}
double col_f64(const db::Row &r, size_t i, double def = 0) {
    auto v = col(r, i);
    if (!v) return def;
    try {
        return std::stod(*v);
    } catch (...) {
        return def;
    }
}
std::string iso_with_tz(const std::string &db_time) {
    auto tp = util::parse_datetime(db_time);
    if (!tp) return db_time;
    return util::format_iso(*tp) + "+00:00";
}
}  // namespace

std::string excerpt(const std::string &text, size_t n) {
    std::string t;
    bool in_ws = false;
    for (char c : text) {
        bool ws = c == ' ' || c == '\n' || c == '\r' || c == '\t';
        if (ws) {
            if (!in_ws) t.push_back(' ');
            in_ws = true;
        } else {
            t.push_back(c);
            in_ws = false;
        }
    }
    // Trim.
    size_t a = t.find_first_not_of(' ');
    if (a == std::string::npos) return "";
    t = t.substr(a, t.find_last_not_of(' ') - a + 1);
    if (t.size() <= n) return t;
    // Python: t[:n-1] + "…" — byte-based slice on a UTF-8 string; keep it
    // simple and cut at n-1 bytes, then drop a trailing partial code point.
    std::string cut = t.substr(0, n - 1);
    while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80)
        cut.pop_back();
    if (!cut.empty() && static_cast<unsigned char>(cut.back()) >= 0xC0) cut.pop_back();
    return cut + "…";
}

std::vector<nlohmann::json> kb_search(db::Db &db, const Settings &settings,
                                      const std::string &query, int limit) {
    try {
        return rag::kb_search(db, settings, query, limit);
    } catch (...) {
        log::warn("studio", "knowledge search failed");
        return {};
    }
}

nlohmann::json sop_context(db::Db &db, int64_t device_id, const std::string &sop_type,
                           const std::optional<std::string> &component,
                           const std::vector<nlohmann::json> &kb) {
    auto dev = db.query_one(
        "SELECT device_code, name, location, model_id FROM devices WHERE id = ?",
        {std::to_string(device_id)});
    std::string code, name, location;
    std::optional<int64_t> model_id;
    if (dev) {
        code = (*dev)[0].value_or("");
        name = (*dev)[1].value_or("");
        location = (*dev)[2].value_or("");
        if ((*dev)[3]) model_id = std::stoll(*(*dev)[3]);
    }
    nlohmann::json model;
    if (model_id) {
        auto m = db.query_one(
            "SELECT model_name, manufacturer, analyzer_type FROM device_models WHERE id = ?",
            {std::to_string(*model_id)});
        if (m) model = {{"model_name", jcell((*m)[0])},
                        {"manufacturer", jcell((*m)[1])},
                        {"analyzer_type", jcell((*m)[2])}};
    }
    nlohmann::json base_sop = nullptr;
    if (model_id) {
        auto b = db.query_one(
            "SELECT id, title, content, version FROM maintenance_sop "
            "WHERE device_model_id = ? AND sop_type = ? AND (version IS NULL OR version != ?) "
            "ORDER BY id LIMIT 1",
            {std::to_string(*model_id), sop_type, kAiDraftVersion});
        if (b) {
            base_sop = {{"id", col_i64(*b, 0)},
                        {"title", jcell((*b)[1])},
                        {"content", jcell((*b)[2])},
                        {"version", jcell((*b)[3])}};
        }
    }
    nlohmann::json alarms = nlohmann::json::array();
    for (const auto &r : db.query(
             "SELECT severity, component_name, message FROM alarms WHERE device_id = ? "
             "AND status = 'active' ORDER BY triggered_at DESC LIMIT 5",
             {std::to_string(device_id)}))
        alarms.push_back({{"severity", jcell(r[0])}, {"component", jcell(r[1])}, {"message", jcell(r[2])}});
    nlohmann::json wos = nlohmann::json::array();
    for (const auto &r : db.query(
             "SELECT id, title, order_type, priority FROM work_orders WHERE device_id = ? "
             "AND status IN ('open','in_progress') ORDER BY id DESC LIMIT 5",
             {std::to_string(device_id)}))
        wos.push_back({{"id", col_i64(r, 0)},
                       {"title", jcell(r[1])},
                       {"order_type", jcell(r[2])},
                       {"priority", jcell(r[3])}});
    nlohmann::json last_diag = nullptr;
    {
        std::string sql =
            "SELECT component_name, diagnosis FROM ai_diagnoses WHERE device_id = ?";
        db::Params params = {std::to_string(device_id)};
        if (component) {
            sql += " AND component_name = ?";
            params.push_back(*component);
        }
        sql += " ORDER BY id DESC LIMIT 1";
        auto d = db.query_one(sql, params);
        if (d)
            last_diag = {{"component", jcell((*d)[0])},
                         {"diagnosis", excerpt((*d)[1].value_or(""), 300)}};
    }
    nlohmann::json parts = nlohmann::json::array();
    if (model_id) {
        for (const auto &r : db.query(
                 "SELECT part_code, name, stock_qty FROM spare_parts WHERE device_model_id = ? "
                 "ORDER BY part_code LIMIT 8",
                 {std::to_string(*model_id)}))
            parts.push_back({{"part_code", jcell(r[0])},
                             {"name", jcell(r[1])},
                             {"stock_qty", static_cast<int>(col_i64(r, 2, 0))}});
    }
    nlohmann::json corr = nullptr;
    if (component) {
        auto c = db.query_one(
            "SELECT r_squared, mean_deviation FROM lab_correlation_results "
            "WHERE device_id = ? AND component_name = ? ORDER BY id DESC LIMIT 1",
            {std::to_string(device_id), *component});
        if (c && (*c)[0] && (*c)[1])
            corr = {{"r_squared", col_f64(*c, 0)}, {"mean_deviation", col_f64(*c, 1)}};
    }
    nlohmann::json kb_json = nlohmann::json::array();
    for (const auto &k : kb)
        kb_json.push_back({{"title", k.value("document_title", "")},
                           {"excerpt", k.value("excerpt", "")},
                           {"score", k.value("score", 0.0)}});
    nlohmann::json device = {{"code", code},
                             {"name", name},
                             {"model", model.is_null() ? nlohmann::json(nullptr)
                                                      : model["model_name"]},
                             {"manufacturer", model.is_null() ? nlohmann::json(nullptr)
                                                             : model["manufacturer"]},
                             {"analyzer_type", model.is_null() ? nlohmann::json(nullptr)
                                                               : model["analyzer_type"]},
                             {"location", location}};
    return {{"device", device},
            {"sop_type", sop_type},
            {"component", component ? nlohmann::json(*component) : nlohmann::json(nullptr)},
            {"base_sop", base_sop},
            {"open_alarms", alarms},
            {"open_work_orders", wos},
            {"last_diagnosis", last_diag},
            {"spare_parts", parts},
            {"correlation", corr},
            {"kb", kb_json}};
}

std::tuple<std::optional<nlohmann::json>, nlohmann::json, nlohmann::json, int> roi_inputs(
    db::Db &db, int64_t device_id, int period_months) {
    std::string since = util::format_db(util::add_seconds(
        util::now_utc(),
        -static_cast<int64_t>(roi::kDaysPerMonth * std::max(1, period_months) * 86400)));
    std::optional<nlohmann::json> asset_d;
    auto a = db.query_one(
        "SELECT asset_code, name, purchase_value, depreciation_years, purchase_date FROM "
        "assets WHERE device_id = ? ORDER BY id LIMIT 1",
        {std::to_string(device_id)});
    if (a) {
        nlohmann::json d;
        d["asset_code"] = jcell((*a)[0]);
        d["name"] = jcell((*a)[1]);
        d["purchase_value"] = (*a)[2] ? nlohmann::json(col_f64(*a, 2)) : nlohmann::json(nullptr);
        d["depreciation_years"] = (*a)[3] ? nlohmann::json(col_i64(*a, 3)) : nlohmann::json(nullptr);
        d["purchase_date"] = jcell((*a)[4]);
        asset_d = d;
    }
    nlohmann::json records = nlohmann::json::array();
    for (const auto &r : db.query(
             "SELECT cost, performed_at FROM maintenance_records WHERE device_id = ? "
             "AND performed_at >= ?",
             {std::to_string(device_id), since}))
        records.push_back({{"cost", r[0] ? nlohmann::json(col_f64(r, 0)) : nlohmann::json(nullptr)},
                           {"performed_at", jcell(r[1])}});
    nlohmann::json wos = nlohmann::json::array();
    for (const auto &r : db.query(
             "SELECT order_type, status, created_at FROM work_orders WHERE device_id = ? "
             "AND created_at >= ?",
             {std::to_string(device_id), since}))
        wos.push_back({{"order_type", jcell(r[0])}, {"status", jcell(r[1])}, {"created_at", jcell(r[2])}});
    auto alarms = db.query_scalar(
        "SELECT COUNT(*) FROM alarms WHERE device_id = ? AND triggered_at >= ?",
        {std::to_string(device_id), since});
    return {asset_d, records, wos, alarms ? std::stoi(*alarms) : 0};
}

std::vector<std::string> device_component_names(db::Db &db, int64_t device_id, int limit) {
    std::vector<std::string> out;
    for (const auto &r : db.query(
             "SELECT component_name FROM device_components WHERE device_id = ? LIMIT ?",
             {std::to_string(device_id), std::to_string(limit)}))
        if (r[0]) out.push_back(*r[0]);
    return out;
}

std::map<std::string, std::vector<std::optional<double>>> series_from_db(
    db::Db &db, int64_t device_id, const std::vector<std::string> &components, int hours,
    int max_points) {
    std::string since = util::format_db(util::add_seconds(util::now_utc(), -hours * 3600));
    std::string in_list = "(";
    for (size_t i = 0; i < components.size(); ++i) {
        if (i) in_list += ",";
        in_list += "?";
    }
    in_list += ")";
    // Stored measurement times may use the 'T' separator (API ingest
    // keeps the client string), while `since` uses format_db's space
    // separator; on SQLite compare via datetime() so both forms match.
    std::string time_cond =
        db.is_sqlite() ? " AND datetime(time) >= datetime(?)" : " AND time >= ?";
    auto rows = db.query(
        "SELECT time, component_name, value FROM measurements WHERE device_id = ? "
        "AND component_name IN " +
            in_list + time_cond + " ORDER BY time ASC",
        [&] {
            db::Params p = {std::to_string(device_id)};
            for (const auto &c : components) p.push_back(c);
            p.push_back(since);
            return p;
        }());
    std::map<std::string, std::map<std::string, double>> by_time;
    std::vector<std::string> times;
    for (const auto &r : rows) {
        if (!r[0] || !r[1] || !r[2]) continue;
        double v = 0;
        try {
            v = std::stod(*r[2]);
        } catch (...) {
            continue;
        }
        if (!by_time.count(*r[0])) times.push_back(*r[0]);
        by_time[*r[0]][*r[1]] = v;
    }
    std::sort(times.begin(), times.end());
    int step = std::max(1, static_cast<int>(times.size()) / std::max(1, max_points));
    std::vector<std::string> sampled;
    for (size_t i = 0; i < times.size(); i += static_cast<size_t>(step)) sampled.push_back(times[i]);
    std::map<std::string, std::vector<std::optional<double>>> out;
    for (const auto &c : components) {
        bool any = false;
        for (const auto &t : sampled)
            if (by_time[t].count(c)) {
                any = true;
                break;
            }
        if (!any) continue;
        std::vector<std::optional<double>> series;
        for (const auto &t : sampled) {
            auto it = by_time[t].find(c);
            series.push_back(it != by_time[t].end() ? std::optional<double>(it->second)
                                                    : std::nullopt);
        }
        out[c] = series;
    }
    return out;
}

nlohmann::json lab_compare(db::Db &db, int64_t device_id, const std::string &component,
                           double window_minutes, const std::string &aggregate,
                           const std::optional<std::string> &date_from,
                           const std::optional<std::string> &date_to) {
    std::string sql =
        "SELECT id, sample_no, sampled_at, lab_value FROM lab_samples WHERE device_id = ? "
        "AND component_name = ?";
    db::Params params = {std::to_string(device_id), component};
    if (date_from) {
        sql += " AND sampled_at >= ?";
        params.push_back(*date_from);
    }
    if (date_to) {
        sql += " AND sampled_at <= ?";
        params.push_back(*date_to);
    }
    sql += " ORDER BY sampled_at ASC";
    auto rows = db.query(sql, params);
    nlohmann::json samples = nlohmann::json::array();
    for (const auto &r : rows) {
        nlohmann::json s;
        s["id"] = col_i64(r, 0);
        s["sample_no"] = jcell(r[1]);
        s["sampled_at"] = r[2] ? nlohmann::json(iso_with_tz(*r[2])) : nlohmann::json(nullptr);
        s["lab_value"] = r[3] ? nlohmann::json(col_f64(r, 3)) : nlohmann::json(nullptr);
        samples.push_back(s);
    }
    std::vector<double> times, values;
    std::vector<std::string> stamped;
    for (const auto &s : samples)
        if (!s["sampled_at"].is_null() && !s["lab_value"].is_null())
            stamped.push_back(s["sampled_at"].get<std::string>());
    if (!stamped.empty()) {
        std::string lo = stamped.front(), hi = stamped.back();
        for (const auto &t : stamped) {
            if (t < lo) lo = t;
            if (t > hi) hi = t;
        }
        auto lo_tp = util::parse_datetime(lo);
        auto hi_tp = util::parse_datetime(hi);
        if (lo_tp && hi_tp) {
            double wmin = window_minutes;
            std::string lo_s = util::format_db(*lo_tp - std::chrono::seconds(static_cast<int64_t>(wmin * 60)));
            std::string hi_s = util::format_db(*hi_tp + std::chrono::seconds(static_cast<int64_t>(wmin * 60)));
            std::string m_time_cond =
                db.is_sqlite()
                    ? "AND datetime(time) >= datetime(?) AND datetime(time) <= datetime(?)"
                    : "AND time >= ? AND time <= ?";
            for (const auto &r : db.query(
                     "SELECT time, value FROM measurements WHERE device_id = ? "
                     "AND component_name = ? " +
                         m_time_cond + " ORDER BY time ASC",
                     {std::to_string(device_id), component, lo_s, hi_s})) {
                auto t = util::parse_datetime(r[0].value_or(""));
                if (!t || !r[1]) continue;
                times.push_back(
                    static_cast<double>(util::to_epoch_seconds(*t)) +
                    util::microseconds_of_second(*t) / 1e6);
                try {
                    values.push_back(std::stod(*r[1]));
                } catch (...) {
                    values.pop_back();
                    times.pop_back();
                }
            }
        }
    }
    auto [pairs, unmatched] = lab::pair_with_measurements(samples, times, values, window_minutes,
                                                          aggregate);
    int with_lab = 0;
    for (const auto &s : samples)
        if (!s["lab_value"].is_null()) ++with_lab;
    // Latest calibration record: same component first, else the device's newest.
    std::optional<nlohmann::json> last_cal;
    auto cal = db.query_one(
        "SELECT calibrated_at, deviation_after, deviation FROM device_calibration_records "
        "WHERE device_id = ? AND component_name = ? ORDER BY calibrated_at DESC, id DESC LIMIT 1",
        {std::to_string(device_id), component});
    if (!cal)
        cal = db.query_one(
            "SELECT calibrated_at, deviation_after, deviation FROM device_calibration_records "
            "WHERE device_id = ? ORDER BY calibrated_at DESC, id DESC LIMIT 1",
            {std::to_string(device_id)});
    if (cal) {
        nlohmann::json c;
        c["calibrated_at"] = (*cal)[0] ? nlohmann::json(iso_with_tz(*(*cal)[0])) : nlohmann::json(nullptr);
        if ((*cal)[1]) c["deviation"] = col_f64(*cal, 1);
        else if ((*cal)[2]) c["deviation"] = col_f64(*cal, 2);
        else c["deviation"] = nullptr;
        last_cal = c;
    }
    auto calibration_link = lab::link_calibration(pairs, last_cal);
    return {{"sample_count", with_lab},
            {"pairs", pairs},
            {"unmatched", unmatched},
            {"stats", lab::compare_stats(pairs)},
            {"calibration_link", calibration_link}};
}

std::vector<int64_t> latest_certification_ids(db::Db &db, std::optional<int64_t> device_id,
                                              const std::optional<std::string> &component_name) {
    std::string sql = "SELECT MAX(id) FROM lab_ai_certifications";
    db::Params params;
    bool has_where = false;
    if (device_id) {
        sql += " WHERE device_id = ?";
        params.push_back(std::to_string(*device_id));
        has_where = true;
    }
    if (component_name) {
        sql += has_where ? " AND component_name = ?" : " WHERE component_name = ?";
        params.push_back(*component_name);
        has_where = true;
    }
    (void)has_where;
    sql += " GROUP BY device_id, component_name";
    std::vector<int64_t> out;
    for (const auto &r : db.query(sql, params))
        if (r[0]) out.push_back(std::stoll(*r[0]));
    return out;
}

nlohmann::json latest_certifications_by_device(
    db::Db &db, const std::optional<std::vector<int64_t>> &device_ids) {
    auto ids = latest_certification_ids(db);
    if (ids.empty()) return nlohmann::json::object();
    std::string in_list = "(";
    db::Params params;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) in_list += ",";
        in_list += "?";
        params.push_back(std::to_string(ids[i]));
    }
    in_list += ")";
    auto now = util::now_utc();
    nlohmann::json out = nlohmann::json::object();
    for (const auto &r : db.query(
             "SELECT id, device_id, component_name, status, score, valid_until, certified_at "
             "FROM lab_ai_certifications WHERE id IN " +
                 in_list,
             params)) {
        int64_t did = col_i64(r, 1);
        if (device_ids) {
            bool found = false;
            for (int64_t id : *device_ids)
                if (id == did) found = true;
            if (!found) continue;
        }
        std::string comp = r[2].value_or("");
        std::optional<util::TimePoint> vu;
        if (r[5]) vu = util::parse_datetime(*r[5]);
        bool expired = vu && *vu < now;
        nlohmann::json item;
        item["component_name"] = comp;
        item["status"] = jcell(r[3]);
        item["score"] = r[4] ? nlohmann::json(col_f64(r, 4)) : nlohmann::json(nullptr);
        item["valid_until"] = vu ? nlohmann::json(iso_with_tz(*r[5])) : nlohmann::json(nullptr);
        item["expired"] = expired;
        item["certified_at"] =
            r[6] ? nlohmann::json(iso_with_tz(*r[6])) : nlohmann::json(nullptr);
        out[std::to_string(did)][devsel::canon_component(nlohmann::json(comp))] = item;
    }
    return out;
}

bool upsert_correlation(db::Db &db, int64_t device_id, const std::string &component,
                        const nlohmann::json &pairs, const nlohmann::json &stats) {
    int n_pairs = stats.value("pairs", 0);
    if (n_pairs < 2) return false;
    double slope = stats["slope"].get<double>();
    double intercept = stats["intercept"].get<double>();
    double mean_dev = 0;
    if (pairs.is_array() && !pairs.empty()) {
        double sum = 0;
        for (const auto &p : pairs)
            sum += std::fabs(p["online"].get<double>() -
                             (slope * p["lab"].get<double>() + intercept));
        mean_dev = sum / pairs.size();
    }
    auto row = db.query_one(
        "SELECT id FROM lab_correlation_results WHERE device_id = ? AND component_name = ?",
        {std::to_string(device_id), component});
    std::string now = util::format_db(util::now_utc());
    if (!row) {
        db.exec_params(
            "INSERT INTO lab_correlation_results (device_id, component_name, sample_count, "
            "r_squared, slope, intercept, mean_deviation, computed_at) VALUES (?,?,?,?,?,?,?,?)",
            {std::to_string(device_id), component, std::to_string(n_pairs),
             std::to_string(tsprof::py_round(stats["r_squared"].get<double>(), 4)),
             std::to_string(tsprof::py_round(slope, 6)),
             std::to_string(tsprof::py_round(intercept, 6)),
             std::to_string(tsprof::py_round(mean_dev, 6)), now});
    } else {
        db.exec_params(
            "UPDATE lab_correlation_results SET sample_count = ?, r_squared = ?, slope = ?, "
            "intercept = ?, mean_deviation = ?, computed_at = ? WHERE id = ?",
            {std::to_string(n_pairs),
             std::to_string(tsprof::py_round(stats["r_squared"].get<double>(), 4)),
             std::to_string(tsprof::py_round(slope, 6)),
             std::to_string(tsprof::py_round(intercept, 6)),
             std::to_string(tsprof::py_round(mean_dev, 6)), now, *(*row)[0]});
    }
    return true;
}

}  // namespace aims::studio
