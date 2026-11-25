// Dataframe -> measurement readings — see measurement_import.h.
#include "measurement_import.h"

#include <algorithm>
#include <cmath>

#include "sql_util.h"
#include "util_time.h"

namespace aims::mimp {
namespace {

std::optional<util::TimePoint> parse_time_cell(const std::string &raw) {
    std::string s = tbl::trim_str(raw);
    if (s.empty() || tbl::lower_ascii(s) == "nan") return std::nullopt;
    std::replace(s.begin(), s.end(), '/', '-');
    return sql::parse_iso_wall(s);
}

bool parse_number_cell(const std::string &raw, double &out) {
    std::string s = tbl::trim_str(raw);
    if (s.empty() || tbl::lower_ascii(s) == "nan") return false;
    try {
        size_t used = 0;
        out = std::stod(s, &used);
        return used == s.size() && std::isfinite(out);
    } catch (...) {
        return false;
    }
}

}  // namespace

bool dataframe_to_measurements(const tbl::TableData &table, int64_t device_id,
                               int64_t import_id,
                               const std::optional<std::string> &time_column,
                               Converted &out, std::string &err) {
    if (table.rows.empty() || table.headers.empty()) {
        err = "File has no columns";
        return false;
    }
    std::string time_col;
    if (time_column && std::find(table.headers.begin(), table.headers.end(), *time_column) !=
                           table.headers.end()) {
        time_col = *time_column;
    } else {
        auto picked = tbl::pick_column(
            table.headers, {"time", "timestamp", "date", "datetime", "time(s)", "时间",
                            "采集时间", "日期"});
        time_col = picked.value_or(table.headers[0]);
    }
    size_t time_idx = 0;
    for (size_t i = 0; i < table.headers.size(); ++i)
        if (table.headers[i] == time_col) time_idx = i;
    std::vector<std::optional<util::TimePoint>> times;
    for (const auto &row : table.rows) {
        std::string cell = time_idx < row.size() ? row[time_idx] : "";
        times.push_back(parse_time_cell(cell));
    }
    bool all_bad = true;
    for (const auto &t : times)
        if (t) all_bad = false;
    if (all_bad) {
        err = "Could not parse any timestamps from column '" + time_col +
              "'. Include a Time/Timestamp/时间 column, or pass time_column explicitly.";
        return false;
    }
    int n_bad_time = 0;
    for (const auto &t : times)
        if (!t) ++n_bad_time;
    if (n_bad_time)
        out.warnings.push_back(std::to_string(n_bad_time) +
                               " row(s) had an unparseable timestamp and were skipped");

    auto comp_col = tbl::pick_column(table.headers, {"component", "component_name", "tag",
                                                     "组分", "参数", "测点"});
    auto value_col = tbl::pick_column(table.headers, {"value", "reading", "数值", "读数",
                                                      "测量值"});
    auto build = [&](util::TimePoint ts, const std::string &comp, double v) {
        chain::Reading r;
        r.time = ts;
        r.component_name = comp;
        r.value = v;
        r.quality = "good";
        r.import_id = import_id;
        return r;
    };
    if (comp_col && value_col) {
        out.format = "long";
        out.columns_detected = {*comp_col, *value_col};
        size_t comp_idx = 0, val_idx = 0;
        for (size_t i = 0; i < table.headers.size(); ++i) {
            if (table.headers[i] == *comp_col) comp_idx = i;
            if (table.headers[i] == *value_col) val_idx = i;
        }
        int n_bad_value = 0;
        for (size_t i = 0; i < table.rows.size(); ++i) {
            if (!times[i]) continue;
            const auto &row = table.rows[i];
            double v = 0;
            std::string raw = val_idx < row.size() ? row[val_idx] : "";
            if (!parse_number_cell(raw, v)) {
                ++n_bad_value;
                continue;
            }
            std::string comp = comp_idx < row.size() ? tbl::trim_str(row[comp_idx]) : "";
            if (comp.empty() || tbl::lower_ascii(comp) == "nan") continue;
            out.rows.push_back(build(*times[i], comp, v));
        }
        if (n_bad_value)
            out.warnings.push_back(std::to_string(n_bad_value) +
                                   " row(s) had a non-numeric value and were skipped");
    } else {
        out.format = "wide";
        std::vector<std::pair<std::string, size_t>> value_cols;
        for (size_t c = 0; c < table.headers.size(); ++c) {
            if (c == time_idx) continue;
            bool any_numeric = false;
            for (const auto &row : table.rows) {
                double v = 0;
                if (c < row.size() && parse_number_cell(row[c], v)) {
                    any_numeric = true;
                    break;
                }
            }
            if (any_numeric) value_cols.emplace_back(tbl::trim_str(table.headers[c]), c);
        }
        if (value_cols.empty()) {
            err = "No numeric measurement columns detected. Expected either one numeric "
                  "column per component, or Component/Value columns.";
            return false;
        }
        for (const auto &[name, _] : value_cols) out.columns_detected.push_back(name);
        for (size_t i = 0; i < table.rows.size(); ++i) {
            if (!times[i]) continue;
            const auto &row = table.rows[i];
            for (const auto &[name, c] : value_cols) {
                double v = 0;
                if (c < row.size() && parse_number_cell(row[c], v))
                    out.rows.push_back(build(*times[i], name, v));
            }
        }
    }
    out.time_column = time_col;
    (void)device_id;
    return true;
}

}  // namespace aims::mimp
