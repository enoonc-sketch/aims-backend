// Device search DB layer — see device_search.h.
#include "device_search.h"

#include <algorithm>
#include <map>
#include <set>

#include "device_selection.h"
#include "roi_analysis.h"
#include "studio_data.h"
#include "util_time.h"

namespace aims::devsearch {
namespace {

const char *kModelBasisZh =
    "型号推荐基于本平台已部署设备的实际运行数据（覆盖的组分、健康分、在线率、报警/工单），"
    "不包含厂商规格书参数（量程、精度、价格）。";
const char *kModelBasisEn =
    "Model recommendations are derived from how devices of that model actually perform on this "
    "platform (components covered, health, uptime, alarms/work orders). They do not include vendor "
    "spec-sheet data such as range, accuracy or price.";

std::string in_list(const std::vector<int64_t> &ids, db::Params &params) {
    std::string out = "(";
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i) out += ",";
        out += "?";
        params.push_back(std::to_string(ids[i]));
    }
    out += ")";
    return out;
}

std::optional<std::string> col(const db::Row &r, size_t i) {
    return i < r.size() ? r[i] : std::nullopt;
}
nlohmann::json jstr(const std::optional<std::string> &v) {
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
}  // namespace

nlohmann::json load_profiles(db::Db &db,
                             const std::optional<std::vector<int64_t>> &device_ids) {
    if (device_ids && device_ids->empty()) return nlohmann::json::array();
    db::Params id_params;
    std::string ids_in = device_ids ? in_list(*device_ids, id_params) : "";
    auto scope = [&](const std::string &col_name) {
        return device_ids ? " AND " + col_name + " IN " + ids_in : "";
    };

    db::Params dev_params = id_params;
    std::string dev_sql =
        "SELECT id, device_code, name, status, health_score, protocol, location, ip_address, "
        "model_id FROM devices";
    if (device_ids) dev_sql += " WHERE id IN " + ids_in;
    dev_sql += " ORDER BY device_code";
    auto dev_rows = db.query(dev_sql, dev_params);
    if (dev_rows.empty()) return nlohmann::json::array();

    std::map<int64_t, nlohmann::json> models;
    for (const auto &r : db.query("SELECT id, model_name, manufacturer, analyzer_type FROM device_models")) {
        nlohmann::json m;
        m["model_name"] = jstr(col(r, 1));
        m["manufacturer"] = jstr(col(r, 2));
        m["analyzer_type"] = jstr(col(r, 3));
        models[col_i64(r, 0)] = m;
    }
    std::map<int64_t, std::string> gw_codes;
    for (const auto &r : db.query("SELECT id, gateway_code FROM gateways"))
        if (r[1]) gw_codes[col_i64(r, 0)] = *r[1];

    std::map<int64_t, std::set<std::string>> gw_by_dev;
    for (const auto &r : db.query(
             "SELECT device_id, gateway_id FROM gateway_devices WHERE 1=1" + scope("device_id"),
             id_params)) {
        int64_t gid = col_i64(r, 1);
        if (gw_codes.count(gid)) gw_by_dev[col_i64(r, 0)].insert(gw_codes[gid]);
    }
    std::map<int64_t, std::vector<nlohmann::json>> comps_by_dev;
    for (const auto &r : db.query(
             "SELECT device_id, component_name, unit, gateway_id FROM device_components "
             "WHERE 1=1" +
                 scope("device_id") + " ORDER BY id",
             id_params)) {
        nlohmann::json c;
        c["name"] = jstr(col(r, 1));
        c["unit"] = jstr(col(r, 2));
        int64_t gid = col_i64(r, 3, -1);
        c["gateway"] = (gid >= 0 && gw_codes.count(gid)) ? nlohmann::json(gw_codes[gid])
                                                          : nlohmann::json(nullptr);
        comps_by_dev[col_i64(r, 0)].push_back(c);
    }
    std::map<int64_t, int> alarms, work_orders, lab;
    for (const auto &r : db.query(
             "SELECT device_id, COUNT(*) FROM alarms WHERE status='active'" + scope("device_id") +
                 " GROUP BY device_id",
             id_params))
        alarms[col_i64(r, 0)] = static_cast<int>(col_i64(r, 1));
    for (const auto &r : db.query(
             "SELECT device_id, COUNT(*) FROM work_orders WHERE status IN ('open','in_progress') "
             "AND device_id IS NOT NULL" +
                 scope("device_id") + " GROUP BY device_id",
             id_params))
        work_orders[col_i64(r, 0)] = static_cast<int>(col_i64(r, 1));
    for (const auto &r : db.query(
             "SELECT device_id, COUNT(*) FROM lab_samples WHERE device_id IS NOT NULL" +
                 scope("device_id") + " GROUP BY device_id",
             id_params))
        lab[col_i64(r, 0)] = static_cast<int>(col_i64(r, 1));

    auto now = util::now_utc();
    std::string since = util::format_db(util::add_seconds(now, -kDataWindowHours * 3600));
    std::map<int64_t, int> points;
    std::map<int64_t, std::vector<std::string>> data_comps;
    for (const auto &r : db.query(
             std::string("SELECT device_id, component_name, COUNT(*) FROM measurements WHERE ") +
                 (db.is_sqlite() ? "datetime(time) >= datetime(?)" : "time >= ?") +
                 scope("device_id") + " GROUP BY device_id, component_name",
             [&] {
                 db::Params p = {since};
                 p.insert(p.end(), id_params.begin(), id_params.end());
                 return p;
             }())) {
        int64_t did = col_i64(r, 0);
        points[did] += static_cast<int>(col_i64(r, 2));
        if (r[1] && !r[1]->empty()) data_comps[did].push_back(*r[1]);
    }

    struct AssetRow {
        std::string code, name;
        std::optional<double> value;
        std::optional<int> dep_years;
        std::optional<std::string> purchase_date;
    };
    std::map<int64_t, AssetRow> assets;
    for (const auto &r : db.query(
             "SELECT device_id, asset_code, name, purchase_value, depreciation_years, "
             "purchase_date FROM assets WHERE device_id IS NOT NULL" +
                 scope("device_id") + " ORDER BY id",
             id_params)) {
        int64_t did = col_i64(r, 0);
        AssetRow row;
        row.code = col(r, 1).value_or("");
        row.name = col(r, 2).value_or("");
        if (r[3]) {
            try {
                row.value = std::stod(*r[3]);
            } catch (...) {
            }
        }
        if (r[4]) {
            try {
                row.dep_years = std::stoi(*r[4]);
            } catch (...) {
            }
        }
        row.purchase_date = col(r, 5);
        auto it = assets.find(did);
        if (it == assets.end() || (!it->second.value && row.value)) assets[did] = row;
    }

    std::string roi_since = util::format_db(util::add_seconds(
        now, -static_cast<int64_t>(roi::kDaysPerMonth * kRoiWindowMonths * 86400)));
    std::map<int64_t, std::vector<nlohmann::json>> maint_records, wo_history;
    for (const auto &r : db.query(
             "SELECT device_id, cost, performed_at FROM maintenance_records "
             "WHERE performed_at >= ?" +
                 scope("device_id"),
             [&] {
                 db::Params p = {roi_since};
                 p.insert(p.end(), id_params.begin(), id_params.end());
                 return p;
             }())) {
        nlohmann::json rec;
        rec["cost"] = r[1] ? nlohmann::json(col_f64(r, 1)) : nlohmann::json(nullptr);
        rec["performed_at"] = jstr(col(r, 2));
        maint_records[col_i64(r, 0)].push_back(rec);
    }
    for (const auto &r : db.query(
             "SELECT device_id, order_type, created_at FROM work_orders "
             "WHERE created_at >= ? AND device_id IS NOT NULL" +
                 scope("device_id"),
             [&] {
                 db::Params p = {roi_since};
                 p.insert(p.end(), id_params.begin(), id_params.end());
                 return p;
             }())) {
        nlohmann::json wo;
        wo["order_type"] = jstr(col(r, 1));
        wo["created_at"] = jstr(col(r, 2));
        wo_history[col_i64(r, 0)].push_back(wo);
    }
    std::map<int64_t, int> alarms_12m;
    for (const auto &r : db.query(
             "SELECT device_id, COUNT(*) FROM alarms WHERE triggered_at >= ?" + scope("device_id") +
                 " GROUP BY device_id",
             [&] {
                 db::Params p = {roi_since};
                 p.insert(p.end(), id_params.begin(), id_params.end());
                 return p;
             }()))
        alarms_12m[col_i64(r, 0)] = static_cast<int>(col_i64(r, 1));

    auto certifications = studio::latest_certifications_by_device(db, device_ids);

    nlohmann::json profiles = nlohmann::json::array();
    for (const auto &r : dev_rows) {
        int64_t did = col_i64(r, 0);
        nlohmann::json p;
        p["id"] = did;
        p["device_code"] = jstr(col(r, 1));
        p["name"] = jstr(col(r, 2));
        p["status"] = col(r, 3).value_or("offline");
        p["health_score"] = col_f64(r, 4, 0);
        p["protocol"] = jstr(col(r, 5));
        p["location"] = jstr(col(r, 6));
        p["ip_address"] = jstr(col(r, 7));
        int64_t model_id = col_i64(r, 8, -1);
        auto mit = model_id >= 0 ? models.find(model_id) : models.end();
        p["model_name"] = mit != models.end() ? mit->second["model_name"] : nlohmann::json(nullptr);
        p["manufacturer"] =
            mit != models.end() ? mit->second["manufacturer"] : nlohmann::json(nullptr);
        p["analyzer_type"] =
            mit != models.end() ? mit->second["analyzer_type"] : nlohmann::json(nullptr);
        p["components"] = comps_by_dev.count(did)
                              ? nlohmann::json(comps_by_dev[did])
                              : nlohmann::json::array();
        p["components_with_data"] = data_comps.count(did) ? nlohmann::json(data_comps[did])
                                                           : nlohmann::json::array();
        std::set<std::string> gws;
        if (gw_by_dev.count(did)) gws = gw_by_dev[did];
        for (const auto &c : p["components"])
            if (c.contains("gateway") && c["gateway"].is_string()) gws.insert(c["gateway"].get<std::string>());
        p["gateways"] = std::vector<std::string>(gws.begin(), gws.end());
        auto ait = assets.find(did);
        p["asset_code"] = ait != assets.end() ? nlohmann::json(ait->second.code) : nlohmann::json(nullptr);
        p["asset_name"] = ait != assets.end() ? nlohmann::json(ait->second.name) : nlohmann::json(nullptr);
        p["active_alarms"] = alarms.count(did) ? alarms[did] : 0;
        p["open_work_orders"] = work_orders.count(did) ? work_orders[did] : 0;
        p["points_24h"] = points.count(did) ? points[did] : 0;
        p["lab_samples"] = lab.count(did) ? lab[did] : 0;
        p["certifications"] = certifications.contains(std::to_string(did))
                                  ? certifications[std::to_string(did)]
                                  : nlohmann::json::object();

        std::vector<std::string> roi_flags;
        if (ait != assets.end() && ait->second.value) {
            nlohmann::json asset_for_roi;
            asset_for_roi["purchase_value"] = *ait->second.value;
            asset_for_roi["depreciation_years"] =
                ait->second.dep_years ? nlohmann::json(*ait->second.dep_years) : nlohmann::json(nullptr);
            asset_for_roi["purchase_date"] = ait->second.purchase_date
                                                 ? nlohmann::json(*ait->second.purchase_date)
                                                 : nlohmann::json(nullptr);
            auto res = roi::compute_roi(asset_for_roi,
                                        maint_records.count(did) ? nlohmann::json(maint_records[did])
                                                                 : nlohmann::json::array(),
                                        wo_history.count(did) ? nlohmann::json(wo_history[did])
                                                              : nlohmann::json::array(),
                                        alarms_12m.count(did) ? alarms_12m[did] : 0,
                                        kRoiWindowMonths);
            for (const auto &f : res["flags"]) roi_flags.push_back(f["code"].get<std::string>());
        }
        p["roi_flags"] = roi_flags;
        profiles.push_back(p);
    }
    return profiles;
}

nlohmann::json search_devices(db::Db &db, const std::optional<std::string> &q,
                              const std::optional<std::string> &status,
                              const std::optional<std::string> &analyzer_type,
                              const std::optional<std::string> &component,
                              const std::optional<std::string> &protocol, int limit) {
    auto parsed = devsel::merge_filters(
        devsel::parse_query(q),
        status ? nlohmann::json(*status) : nlohmann::json(nullptr),
        analyzer_type ? nlohmann::json(*analyzer_type) : nlohmann::json(nullptr),
        component ? nlohmann::json(*component) : nlohmann::json(nullptr),
        protocol ? nlohmann::json(*protocol) : nlohmann::json(nullptr));
    auto [total, hits] = devsel::search(load_profiles(db), parsed, limit);
    return {{"query", q.value_or("")},
            {"parsed", devsel::describe_parsed(parsed)},
            {"total", total},
            {"items", hits}};
}

nlohmann::json select_devices(db::Db &db, const std::optional<std::string> &query,
                              const nlohmann::json &components,
                              const std::optional<std::string> &analyzer_type,
                              const std::optional<std::string> &protocol, bool online_only,
                              double min_health, const std::optional<std::string> &location,
                              int limit) {
    auto req = devsel::build_requirement(
        query, components,
        analyzer_type ? nlohmann::json(*analyzer_type) : nlohmann::json(nullptr),
        protocol ? nlohmann::json(*protocol) : nlohmann::json(nullptr), online_only, min_health,
        location);
    auto profiles = load_profiles(db);
    auto [considered, ranked] = devsel::rank_devices(profiles, req, limit, kMinPoints24h);
    nlohmann::json devices = nlohmann::json::array();
    for (const auto &r : ranked) {
        auto hit = devsel::to_hit(r["profile"], r["score"].get<double>());
        hit["fit"] = r["fit"];
        hit["missing_components"] = r["missing_components"];
        hit["reasons"] = r["reasons"];
        devices.push_back(hit);
    }
    return {{"requirement", devsel::describe_requirement(req)},
            {"total_devices", static_cast<int>(profiles.size())},
            {"considered", considered},
            {"devices", devices},
            {"models", devsel::rank_models(profiles, req, limit)},
            {"basis_zh", kModelBasisZh},
            {"basis_en", kModelBasisEn}};
}

std::tuple<nlohmann::json, int, nlohmann::json, nlohmann::json> select_devices_raw(
    db::Db &db, const std::string &query, int limit) {
    auto req = devsel::build_requirement(query);
    auto profiles = load_profiles(db);
    auto [considered, ranked] = devsel::rank_devices(profiles, req, limit, kMinPoints24h);
    return {req, considered, ranked, devsel::rank_models(profiles, req, 3)};
}

std::optional<nlohmann::json> device_context(db::Db &db, int64_t device_id) {
    auto profiles = load_profiles(db, std::vector<int64_t>{device_id});
    if (profiles.empty()) return std::nullopt;
    return nlohmann::json{{"device", devsel::to_hit(profiles[0])},
                          {"links", devsel::build_links(profiles[0])}};
}

nlohmann::json device_facets(db::Db &db) {
    return devsel::build_facets(load_profiles(db));
}

}  // namespace aims::devsearch
