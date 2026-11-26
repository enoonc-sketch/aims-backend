// ExternalController — see external_controller.h.
#include "controllers/external_controller.h"

#include <curl/curl.h>

#include <map>
#include <regex>
#include <set>
#include <tuple>

#include "controllers/stage4_common.h"
#include "crypto_fernet.h"
#include "data_chain.h"
#include "data_continuity.h"
#include "data_health.h"
#include "ssrf_guard.h"

namespace aims::http {
namespace {

constexpr const char *kSrcCols =
    "id, name, base_url, login_url, username, password_encrypted, username_selector, "
    "password_selector, submit_selector, login_success_selector, is_enabled, status, "
    "last_login_at, last_error, created_at, updated_at";
constexpr const char *kDbCols =
    "id, source_id, name, list_url, download_selector, pre_download_steps, data_format, "
    "device_code_column, component_column, time_column, value_column, default_device_code, "
    "default_component_name, auto_refresh_enabled, refresh_interval_minutes, "
    "expected_interval_minutes, is_enabled, last_synced_at, last_status, last_error, "
    "last_rows_imported, created_at";
constexpr const char *kLogCols =
    "id, database_id, triggered_by, status, file_name, rows_downloaded, rows_imported, "
    "gaps_found, error_message, started_at, finished_at";
constexpr const char *kGapCols =
    "id, database_id, device_id, component_name, gap_start, gap_end, gap_minutes, "
    "severity, alarm_id, resolved, detected_at";

nlohmann::json src_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["name"] = sql::cell_str(r, 1).value_or("");
    out["base_url"] = sql::cell_str(r, 2).value_or("");
    out["login_url"] = sql::cell_str(r, 3).value_or("");
    out["username"] = sql::cell_str(r, 4).value_or("");
    out["username_selector"] = sql::cell_str(r, 6).value_or("");
    out["password_selector"] = sql::cell_str(r, 7).value_or("");
    out["submit_selector"] = sql::cell_str(r, 8).value_or("");
    out["login_success_selector"] = j_str(sql::cell_str(r, 9));
    out["is_enabled"] = sql::cell_bool(r, 10);
    out["status"] = sql::cell_str(r, 11).value_or("untested");
    out["last_login_at"] = j_iso(sql::cell_str(r, 12));
    out["last_error"] = j_str(sql::cell_str(r, 13));
    out["created_at"] = j_iso(sql::cell_str(r, 14));
    return out;
}

nlohmann::json db_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["source_id"] = sql::cell_int(r, 1).value_or(0);
    out["name"] = sql::cell_str(r, 2).value_or("");
    out["list_url"] = sql::cell_str(r, 3).value_or("");
    out["download_selector"] = sql::cell_str(r, 4).value_or("text=下载");
    auto steps = sql::cell_str(r, 5);
    if (steps && !steps->empty()) {
        try {
            out["pre_download_steps"] = nlohmann::json::parse(*steps);
        } catch (...) {
            out["pre_download_steps"] = nullptr;
        }
    } else {
        out["pre_download_steps"] = nullptr;
    }
    out["data_format"] = sql::cell_str(r, 6).value_or("csv");
    out["device_code_column"] = j_str(sql::cell_str(r, 7));
    out["component_column"] = j_str(sql::cell_str(r, 8));
    out["time_column"] = j_str(sql::cell_str(r, 9));
    out["value_column"] = j_str(sql::cell_str(r, 10));
    out["default_device_code"] = j_str(sql::cell_str(r, 11));
    out["default_component_name"] = j_str(sql::cell_str(r, 12));
    out["auto_refresh_enabled"] = sql::cell_bool(r, 13);
    out["refresh_interval_minutes"] = sql::cell_json_int(r, 14);
    out["expected_interval_minutes"] = sql::cell_int(r, 15).value_or(60);
    out["is_enabled"] = sql::cell_bool(r, 16);
    out["last_synced_at"] = j_iso(sql::cell_str(r, 17));
    out["last_status"] = sql::cell_str(r, 18).value_or("never_run");
    out["last_error"] = j_str(sql::cell_str(r, 19));
    out["last_rows_imported"] = sql::cell_int(r, 20).value_or(0);
    out["created_at"] = j_iso(sql::cell_str(r, 21));
    return out;
}

nlohmann::json log_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["database_id"] = sql::cell_int(r, 1).value_or(0);
    out["triggered_by"] = sql::cell_str(r, 2).value_or("manual");
    out["status"] = sql::cell_str(r, 3).value_or("running");
    out["file_name"] = j_str(sql::cell_str(r, 4));
    out["rows_downloaded"] = sql::cell_int(r, 5).value_or(0);
    out["rows_imported"] = sql::cell_int(r, 6).value_or(0);
    out["gaps_found"] = sql::cell_int(r, 7).value_or(0);
    out["error_message"] = j_str(sql::cell_str(r, 8));
    out["started_at"] = j_iso(sql::cell_str(r, 9));
    out["finished_at"] = j_iso(sql::cell_str(r, 10));
    return out;
}

nlohmann::json gap_json(const db::Row &r) {
    nlohmann::json out;
    out["id"] = sql::cell_int(r, 0).value_or(0);
    out["database_id"] = sql::cell_json_int(r, 1);
    out["device_id"] = sql::cell_int(r, 2).value_or(0);
    out["component_name"] = sql::cell_str(r, 3).value_or("");
    out["gap_start"] = j_iso(sql::cell_str(r, 4));
    out["gap_end"] = j_iso(sql::cell_str(r, 5));
    out["gap_minutes"] = sql::cell_json_number(r, 6);
    out["severity"] = sql::cell_str(r, 7).value_or("info");
    out["alarm_id"] = sql::cell_json_int(r, 8);
    out["resolved"] = sql::cell_bool(r, 9);
    out["detected_at"] = j_iso(sql::cell_str(r, 10));
    return out;
}

std::optional<db::Row> load_src(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kSrcCols +
                            " FROM external_sources WHERE id = ?",
                        {std::to_string(id)});
}
std::optional<db::Row> load_db(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kDbCols +
                            " FROM external_databases WHERE id = ?",
                        {std::to_string(id)});
}
std::optional<db::Row> load_log(db::Db &db, int64_t id) {
    return db.query_one(std::string("SELECT ") + kLogCols +
                            " FROM external_sync_logs WHERE id = ?",
                        {std::to_string(id)});
}

// ------------------------------------------------------- HTTP (libcurl) --
struct HttpResult {
    long code = 0;
    std::string body;
    std::string error;
};

size_t curl_write(char *ptr, size_t size, size_t nmemb, void *userdata) {
    auto *s = static_cast<std::string *>(userdata);
    s->append(ptr, size * nmemb);
    return size * nmemb;
}

class CurlSession {
public:
    CurlSession() : h_(curl_easy_init()) {
        if (h_) {
            curl_easy_setopt(h_, CURLOPT_WRITEFUNCTION, curl_write);
            curl_easy_setopt(h_, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(h_, CURLOPT_MAXREDIRS, 5L);
            curl_easy_setopt(h_, CURLOPT_TIMEOUT, 30L);
            curl_easy_setopt(h_, CURLOPT_CONNECTTIMEOUT, 10L);
            curl_easy_setopt(h_, CURLOPT_USERAGENT, "AIMS/1.0");
            curl_easy_setopt(h_, CURLOPT_COOKIEFILE, "");
        }
    }
    ~CurlSession() {
        if (h_) curl_easy_cleanup(h_);
    }
    bool ok() const { return h_ != nullptr; }

    HttpResult get(const std::string &url) {
        HttpResult r;
        curl_easy_setopt(h_, CURLOPT_URL, url.c_str());
        curl_easy_setopt(h_, CURLOPT_HTTPGET, 1L);
        curl_easy_setopt(h_, CURLOPT_WRITEDATA, &r.body);
        CURLcode rc = curl_easy_perform(h_);
        if (rc != CURLE_OK) {
            r.error = curl_easy_strerror(rc);
            return r;
        }
        curl_easy_getinfo(h_, CURLINFO_RESPONSE_CODE, &r.code);
        return r;
    }
    HttpResult post(const std::string &url, const std::string &fields) {
        HttpResult r;
        curl_easy_setopt(h_, CURLOPT_URL, url.c_str());
        curl_easy_setopt(h_, CURLOPT_POST, 1L);
        curl_easy_setopt(h_, CURLOPT_POSTFIELDS, fields.c_str());
        curl_easy_setopt(h_, CURLOPT_POSTFIELDSIZE, static_cast<long>(fields.size()));
        curl_easy_setopt(h_, CURLOPT_WRITEDATA, &r.body);
        CURLcode rc = curl_easy_perform(h_);
        if (rc != CURLE_OK) {
            r.error = curl_easy_strerror(rc);
            return r;
        }
        curl_easy_getinfo(h_, CURLINFO_RESPONSE_CODE, &r.code);
        return r;
    }

private:
    CURL *h_ = nullptr;
};

std::string url_encode(CURL *h, const std::string &s) {
    char *e = curl_easy_escape(h, s.c_str(), static_cast<int>(s.size()));
    if (!e) return s;
    std::string out(e);
    curl_free(e);
    return out;
}

// input[name='x'] / input[name="x"] -> "x"; anything else -> "".
std::string selector_input_name(const std::string &sel) {
    static const std::regex re(R"(name\s*=\s*['"]([^'"]+)['"])");
    std::smatch m;
    if (std::regex_search(sel, m, re)) return m[1].str();
    return "";
}

// Resolve a possibly-relative href against a page URL.
std::string resolve_url(const std::string &base, const std::string &href) {
    if (href.rfind("http://", 0) == 0 || href.rfind("https://", 0) == 0) return href;
    auto scheme_end = base.find("://");
    if (scheme_end == std::string::npos) return href;
    std::string origin = base.substr(0, base.find('/', scheme_end + 3));
    if (!href.empty() && href[0] == '/') return origin + href;
    auto slash = base.rfind('/');
    if (slash == std::string::npos || slash < scheme_end + 3) return origin + "/" + href;
    return base.substr(0, slash + 1) + href;
}

// Whether `html` contains the element a login-success selector points at.
bool success_selector_present(const std::string &html, const std::string &sel) {
    if (sel.rfind("text=", 0) == 0) return html.find(sel.substr(5)) != std::string::npos;
    if (!sel.empty() && sel[0] == '#') {
        return html.find("id=\"" + sel.substr(1) + "\"") != std::string::npos ||
               html.find("id='" + sel.substr(1) + "'") != std::string::npos;
    }
    if (!sel.empty() && sel[0] == '.') {
        return html.find(sel.substr(1)) != std::string::npos;
    }
    return html.find(sel) != std::string::npos;
}

// Try to log into a source over plain HTTP. Returns "" on success, else a
// ScraperError-shaped message (first line only, like Python's _first_line).
std::string http_login(CurlSession &sess, const db::Row &src, const std::string &password,
                       std::string &list_html_out) {
    std::string name = sql::cell_str(src, 1).value_or("");
    std::string login_url = sql::cell_str(src, 3).value_or("");
    std::string username = sql::cell_str(src, 4).value_or("");
    std::string user_sel = sql::cell_str(src, 6).value_or("input[name='username']");
    std::string pass_sel = sql::cell_str(src, 7).value_or("input[name='password']");
    std::string success_sel = sql::cell_str(src, 9).value_or("");

    std::string resolved;
    try {
        resolved = ssrf::resolve_public_url(login_url, "login_url").url;
    } catch (const std::invalid_argument &e) {
        return std::string("无法打开或操作 ") + name + " 的登录页：" + e.what() +
               "。请检查 login_url 是否可访问（域名 / 证书 / 网络）以及 *_selector 配置。";
    }
    HttpResult page = sess.get(resolved);
    if (!page.error.empty() || page.code == 0) {
        return "无法打开或操作 " + name + " 的登录页：" + page.error +
               "。请检查 login_url 是否可访问（域名 / 证书 / 网络）以及 *_selector 配置。";
    }
    if (page.code >= 400) {
        return "无法打开或操作 " + name + " 的登录页：HTTP " + std::to_string(page.code) +
               "。请检查 login_url 是否可访问（域名 / 证书 / 网络）以及 *_selector 配置。";
    }
    std::string user_name = selector_input_name(user_sel);
    std::string pass_name = selector_input_name(pass_sel);
    if (user_name.empty()) user_name = "username";
    if (pass_name.empty()) pass_name = "password";
    // The configured inputs must exist on the login page.
    std::string probe = "name=\"" + user_name + "\"";
    std::string probe2 = "name='" + user_name + "'";
    if (page.body.find(probe) == std::string::npos &&
        page.body.find(probe2) == std::string::npos) {
        return "登录 " + name +
               " 超时/失败：找不到元素或登录后未出现预期页面 (username input not found)。"
               " 请检查 login_url / *_selector 配置是否与站点当前页面一致。";
    }
    std::string action = login_url;
    static const std::regex form_re("<form[^>]*action\\s*=\\s*[\"']([^\"']*)[\"']",
                                    std::regex::icase);
    std::smatch fm;
    if (std::regex_search(page.body, fm, form_re) && !fm[1].str().empty())
        action = resolve_url(resolved, fm[1].str());
    CURL *h = curl_easy_init();
    std::string fields = url_encode(h, user_name) + "=" + url_encode(h, username) + "&" +
                         url_encode(h, pass_name) + "=" + url_encode(h, password);
    curl_easy_cleanup(h);
    HttpResult after = sess.post(action, fields);
    if (!after.error.empty() || after.code == 0) {
        return "无法打开或操作 " + name + " 的登录页：" + after.error +
               "。请检查 login_url 是否可访问（域名 / 证书 / 网络）以及 *_selector 配置。";
    }
    if (!success_sel.empty() && !success_selector_present(after.body, success_sel)) {
        return "登录 " + name +
               " 超时/失败：找不到元素或登录后未出现预期页面 (login success selector not found)。"
               " 请检查 login_url / *_selector 配置是否与站点当前页面一致。";
    }
    list_html_out = after.body;
    return "";
}

// Find a download link on the list page and fetch the file bytes.
std::string http_download(CurlSession &sess, const db::Row &dbrow,
                          const std::string &list_html_hint, std::string &file_name_out,
                          std::string &raw_out) {
    std::string name = sql::cell_str(dbrow, 2).value_or("");
    std::string list_url = sql::cell_str(dbrow, 3).value_or("");
    std::string resolved;
    try {
        resolved = ssrf::resolve_public_url(list_url, "list_url").url;
    } catch (const std::invalid_argument &e) {
        return std::string("数据库「") + name + "」下载失败：" + e.what() +
               "。请检查 list_url 是否可访问以及 download_selector / pre_download_steps 配置。";
    }
    HttpResult page = sess.get(resolved);
    if (!page.error.empty() || page.code == 0) {
        return "数据库「" + name + "」下载失败：" + page.error +
               "。请检查 list_url 是否可访问以及 download_selector / pre_download_steps 配置。";
    }
    if (page.code >= 400) {
        return "数据库「" + name + "」下载失败：HTTP " + std::to_string(page.code) +
               "。请检查 list_url 是否可访问以及 download_selector / pre_download_steps 配置。";
    }
    static const std::regex link_re("<a[^>]*href\\s*=\\s*[\"']([^\"']+)[\"'][^>]*>(.*?)</a>",
                                    std::regex::icase);
    std::string href;
    auto begin = std::sregex_iterator(page.body.begin(), page.body.end(), link_re);
    auto end = std::sregex_iterator();
    for (auto it = begin; it != end; ++it) {
        std::string h = (*it)[1].str();
        std::string text = (*it)[2].str();
        std::string lh = sql::lower_ascii(h);
        if (lh.size() >= 4 &&
            (lh.ends_with(".csv") || lh.ends_with(".xlsx") || lh.ends_with(".xls") ||
             lh.ends_with(".json")) &&
            (text.find("下载") != std::string::npos ||
             sql::lower_ascii(text).find("download") != std::string::npos ||
             lh.find("download") != std::string::npos ||
             lh.find("export") != std::string::npos)) {
            href = h;
            break;
        }
        if (href.empty() && (lh.find("download") != std::string::npos ||
                             lh.find("export") != std::string::npos))
            href = h;
    }
    if (href.empty()) {
        return "数据库「" + name +
               "」下载失败：无法在列表页找到下载链接（C++ 实现无浏览器，无法点击下载按钮）。"
               "请检查 list_url 是否可访问以及 download_selector / pre_download_steps 配置。";
    }
    std::string file_url = resolve_url(resolved, href);
    HttpResult file = sess.get(file_url);
    if (!file.error.empty() || file.code == 0 || file.code >= 400) {
        return "数据库「" + name + "」下载失败：" +
               (file.error.empty() ? "HTTP " + std::to_string(file.code) : file.error) +
               "。请检查 list_url 是否可访问以及 download_selector / pre_download_steps 配置。";
    }
    raw_out = file.body;
    auto slash = file_url.rfind('/');
    file_name_out = slash == std::string::npos ? file_url : file_url.substr(slash + 1);
    auto q = file_name_out.find('?');
    if (q != std::string::npos) file_name_out = file_name_out.substr(0, q);
    if (file_name_out.empty())
        file_name_out = "database_" + std::to_string(sql::cell_int(dbrow, 0).value_or(0)) + "." +
                        sql::cell_str(dbrow, 6).value_or("csv");
    (void)list_html_hint;
    return "";
}

struct ImportStats {
    int rows_downloaded = 0;
    int rows_imported = 0;
    std::set<int64_t> device_ids;
    std::optional<int64_t> import_id;
    std::vector<std::string> warnings;
};

// Mirrors external_import.import_database_file (CSV/Excel/JSON via the
// table-import reader; JSON unwraps data/rows/records/items).
ImportStats import_database_file(db::Db &db, const db::Row &dbrow, const std::string &raw,
                                 const std::string &file_name) {
    ImportStats stats;
    if (raw.empty()) {
        stats.warnings.push_back("下载得到的文件为空");
        return stats;
    }
    tbl::TableData table;
    std::string fmt = sql::lower_ascii(sql::cell_str(dbrow, 6).value_or("csv"));
    if (fmt == "json") {
        nlohmann::json data;
        try {
            data = nlohmann::json::parse(raw);
        } catch (const std::exception &e) {
            throw std::runtime_error(std::string("Could not parse JSON file: ") + e.what());
        }
        if (data.is_object()) {
            for (const char *k : {"data", "rows", "records", "items"}) {
                if (data.contains(k) && data[k].is_array()) {
                    data = data[k];
                    break;
                }
            }
        }
        if (!data.is_array())
            throw std::runtime_error(
                "Expected a JSON array of records (optionally wrapped in {\"data\": [...]})");
        std::vector<std::string> headers;
        std::map<std::string, size_t> idx;
        for (const auto &rec : data) {
            if (!rec.is_object()) continue;
            std::vector<std::string> row;
            for (auto it = rec.begin(); it != rec.end(); ++it) {
                if (!idx.count(it.key())) {
                    idx[it.key()] = headers.size();
                    headers.push_back(it.key());
                }
                row.resize(headers.size());
                const auto &v = it.value();
                if (v.is_string())
                    row[idx[it.key()]] = v.get<std::string>();
                else if (v.is_number())
                    row[idx[it.key()]] = sql::fmt_double(v.get<double>());
                else if (v.is_boolean())
                    row[idx[it.key()]] = v.get<bool>() ? "true" : "false";
                else if (!v.is_null())
                    row[idx[it.key()]] = v.dump();
            }
            for (auto &r : table.rows) r.resize(headers.size());
            row.resize(headers.size());
            table.rows.push_back(row);
        }
        table.headers = headers;
    } else {
        std::string terr;
        if (!tbl::read_table(raw, file_name, table, terr))
            throw std::runtime_error(terr);
    }
    stats.rows_downloaded = static_cast<int>(table.rows.size());
    if (table.rows.empty()) {
        stats.warnings.push_back("文件中没有数据行");
        return stats;
    }
    auto pick = [&](const std::optional<std::string> &configured,
                    std::vector<std::string> cands) -> std::optional<std::string> {
        if (configured && !configured->empty() &&
            std::find(table.headers.begin(), table.headers.end(), *configured) !=
                table.headers.end())
            return *configured;
        return tbl::pick_column(table.headers, cands);
    };
    auto device_col = pick(sql::cell_str(dbrow, 7),
                           {"device_code", "设备编号", "设备号", "device", "设备"});
    auto comp_col = pick(sql::cell_str(dbrow, 8),
                         {"component_name", "component", "组分", "参数", "measurement"});
    auto time_col = pick(sql::cell_str(dbrow, 9),
                         {"time", "timestamp", "时间", "采集时间", "date"});
    auto value_col = pick(sql::cell_str(dbrow, 10),
                          {"value", "数值", "值", "reading"});
    if (!time_col || !value_col)
        throw std::runtime_error(
            "无法识别时间列/数值列，请在数据库配置里显式指定 time_column / value_column"
            "（文件列名：" +
            [&] {
                std::string s;
                for (size_t i = 0; i < table.headers.size(); ++i) {
                    if (i) s += ", ";
                    s += table.headers[i];
                }
                return s;
            }() +
            "）");
    if (!device_col && !sql::cell_str(dbrow, 11))
        throw std::runtime_error(
            "无法识别设备编号列，且未配置 default_device_code —— "
            "如果这个数据库整份文件只对应一台设备，请在配置里填 default_device_code");
    if (!comp_col && !sql::cell_str(dbrow, 12))
        throw std::runtime_error(
            "无法识别组分/参数列，且未配置 default_component_name —— "
            "如果这个数据库整份文件只对应一个组分，请在配置里填 default_component_name");
    std::map<std::string, size_t> col_idx;
    for (size_t i = 0; i < table.headers.size(); ++i) col_idx[table.headers[i]] = i;
    auto cell = [&](const std::vector<std::string> &row, const std::string &col) -> std::string {
        auto it = col_idx.find(col);
        if (it == col_idx.end() || it->second >= row.size()) return "";
        return row[it->second];
    };
    int64_t db_id = sql::cell_int(dbrow, 0).value_or(0);
    db.exec_params(
        "INSERT INTO measurement_imports (file_name, row_count, column_count, status, "
        "source, external_database_id) VALUES (?,?,?,?,?,?)",
        {file_name, std::to_string(table.rows.size()),
         std::to_string(table.headers.size()), "processing", "cloud",
         std::to_string(db_id)});
    int64_t batch_id = db.last_insert_rowid();
    stats.import_id = batch_id;
    std::map<std::string, std::optional<chain::DeviceRow>> device_cache;
    std::map<int64_t, std::vector<chain::Reading>> pending;
    std::map<int64_t, chain::DeviceRow> devices_by_id;
    std::set<std::tuple<int64_t, std::string, std::string>> pending_keys;
    int bad_device = 0, bad_time = 0, bad_value = 0;
    for (const auto &row : table.rows) {
        std::string device_code = device_col ? tbl::clean_str(cell(row, *device_col))
                                                     .value_or("")
                                             : sql::cell_str(dbrow, 11).value_or("");
        std::string component = comp_col ? tbl::clean_str(cell(row, *comp_col)).value_or("")
                                         : sql::cell_str(dbrow, 12).value_or("");
        auto ts = tbl::clean_datetime(cell(row, *time_col));
        auto value = tbl::clean_number(cell(row, *value_col));
        if (!ts) {
            ++bad_time;
            continue;
        }
        if (!value) {
            ++bad_value;
            continue;
        }
        if (device_code.empty() || component.empty()) {
            ++bad_device;
            continue;
        }
        if (!device_cache.count(device_code)) {
            auto d = load_device_by_code(db, device_code);
            if (d) {
                chain::DeviceRow dr;
                dr.id = sql::cell_int(*d, 0).value_or(0);
                dr.device_code = sql::cell_str(*d, 1).value_or("");
                dr.status = sql::cell_str(*d, 6).value_or("offline");
                dr.model_id = sql::cell_int(*d, 3);
                device_cache[device_code] = dr;
            } else {
                device_cache[device_code] = std::nullopt;
            }
        }
        auto device = device_cache[device_code];
        if (!device) {
            ++bad_device;
            continue;
        }
        stats.device_ids.insert(device->id);
        auto key = std::make_tuple(device->id, component, *ts);
        if (pending_keys.count(key)) continue;
        auto exists = db.query_one(
            "SELECT time FROM measurements WHERE time = ? AND device_id = ? AND "
            "component_name = ?",
            {*ts, std::to_string(device->id), component});
        if (exists) continue;
        pending_keys.insert(key);
        devices_by_id[device->id] = *device;
        chain::Reading rd;
        rd.time = *sql::parse_iso_wall(*ts);
        rd.component_name = component;
        rd.value = *value;
        rd.quality = "good";
        rd.import_id = batch_id;
        pending[device->id].push_back(rd);
        ++stats.rows_imported;
    }
    for (auto &[device_id, rows] : pending) {
        chain::process_readings(db, devices_by_id[device_id], rows, false);
    }
    if (bad_device)
        stats.warnings.push_back(std::to_string(bad_device) +
                                 " 行的设备编号无法识别或在系统中不存在，已跳过"
                                 "（需先在设备管理里创建对应设备）");
    if (bad_time)
        stats.warnings.push_back(std::to_string(bad_time) + " 行时间戳无法解析，已跳过");
    if (bad_value)
        stats.warnings.push_back(std::to_string(bad_value) + " 行数值无法解析，已跳过");
    if (stats.device_ids.size() == 1) {
        db.exec_params("UPDATE measurement_imports SET device_id = ? WHERE id = ?",
                       {std::to_string(*stats.device_ids.begin()),
                        std::to_string(batch_id)});
    }
    db.exec_params("UPDATE measurement_imports SET status = 'done' WHERE id = ?",
                   {std::to_string(batch_id)});
    return stats;
}

void sync_fail(db::Db &db, const db::Row &src, const db::Row &dbrow, int64_t log_id,
               const std::string &message) {
    auto now = util::format_db(util::now_utc());
    db.exec_params(
        "UPDATE external_sync_logs SET status='failed', error_message=?, finished_at=? "
        "WHERE id=?",
        {message, now, std::to_string(log_id)});
    db.exec_params(
        "UPDATE external_databases SET last_status='failed', last_error=? WHERE id=?",
        {message, std::to_string(sql::cell_int(dbrow, 0).value_or(0))});
    if (!src.empty()) {
        std::string status = message.find("登录") != std::string::npos ? "login_failed" : "error";
        db.exec_params(
            "UPDATE external_sources SET status=?, last_error=? WHERE id=?",
            {status, message, std::to_string(sql::cell_int(src, 0).value_or(0))});
    }
    db.commit();
}

// Runs one end-to-end sync, mirroring run_sync_for_database. Returns the
// refreshed log row.
db::Row run_sync(db::Db &db, const db::Row &dbrow, const std::string &triggered_by) {
    int64_t db_id = sql::cell_int(dbrow, 0).value_or(0);
    int64_t src_id = sql::cell_int(dbrow, 1).value_or(0);
    auto src = load_src(db, src_id);
    auto now = util::format_db(util::now_utc());
    // NOTE: rows_downloaded/rows_imported/gaps_found are NOT NULL without a
    // DEFAULT in the DDL (the Python model supplies 0); omitting them made
    // this INSERT fail, leaving log_id stale and load_log() empty below.
    db.exec_params(
        "INSERT INTO external_sync_logs (database_id, triggered_by, status, started_at, "
        "rows_downloaded, rows_imported, gaps_found) VALUES (?,?,?, ?, 0, 0, 0)",
        {std::to_string(db_id), triggered_by, "running", now});
    int64_t log_id = db.last_insert_rowid();
    db.exec_params("UPDATE external_databases SET last_status='running' WHERE id=?",
                   {std::to_string(db_id)});
    db.commit();
    auto fail = [&](const std::string &msg) {
        sync_fail(db, src.value_or(db::Row{}), dbrow, log_id, msg);
        auto lg = load_log(db, log_id);
        if (lg) return *lg;
        // Defensive: never dereference an empty optional (that was UB and
        // crashed the server with a double free). kLogCols order:
        // id, database_id, triggered_by, status, file_name,
        // rows_downloaded, rows_imported, gaps_found, error_message,
        // started_at, finished_at.
        return db::Row{std::to_string(log_id), std::to_string(db_id), triggered_by,
                       "failed", std::nullopt, "0", "0", "0", msg, now, now};
    };
    if (!src) return fail("对应的数据源站点不存在或已被删除");
    if (!sql::cell_bool(*src, 10))
        return fail("数据源「" + sql::cell_str(*src, 1).value_or("") + "」已被禁用");
    if (!sql::cell_bool(dbrow, 16))
        return fail("数据库「" + sql::cell_str(dbrow, 2).value_or("") + "」已被禁用");
    CurlSession sess;
    if (!sess.ok()) return fail("无法初始化 HTTP 客户端");
    std::string password;
    auto enc = sql::cell_str(*src, 5).value_or("");
    if (!enc.empty()) {
        auto dec = crypto::decrypt_secret(enc, app_context().settings.secret_key);
        if (!dec) return fail("数据源密码解密失败（SECRET_KEY 可能已轮换，请重新录入密码）");
        password = *dec;
    }
    std::string list_hint;
    std::string login_err = http_login(sess, *src, password, list_hint);
    if (!login_err.empty()) return fail(login_err);
    // Login ok — record it on the source like Python does.
    db.exec_params(
        "UPDATE external_sources SET status='ok', last_login_at=?, last_error=NULL "
        "WHERE id=?",
        {now, std::to_string(src_id)});
    db.commit();
    std::string file_name, raw;
    std::string dl_err = http_download(sess, dbrow, list_hint, file_name, raw);
    if (!dl_err.empty()) return fail(dl_err);
    // Import inside a SAVEPOINT: a failure discards just this sync's import.
    db.exec_params("SAVEPOINT aims_ext_sync", {});
    ImportStats stats;
    try {
        stats = import_database_file(db, dbrow, raw, file_name);
    } catch (const std::exception &e) {
        db.exec_params("ROLLBACK TO SAVEPOINT aims_ext_sync", {});
        db.exec_params("RELEASE SAVEPOINT aims_ext_sync", {});
        return fail(e.what());
    }
    db.exec_params("RELEASE SAVEPOINT aims_ext_sync", {});
    int gaps = cont::check_continuity_for_database(
        db,
        {db_id, sql::cell_str(dbrow, 2).value_or(""),
         static_cast<int>(sql::cell_int(dbrow, 15).value_or(60))},
        std::vector<int64_t>(stats.device_ids.begin(), stats.device_ids.end()));
    std::string warn_join;
    for (size_t i = 0; i < stats.warnings.size(); ++i) {
        if (i) warn_join += "; ";
        warn_join += stats.warnings[i];
    }
    db.exec_params(
        "UPDATE external_sync_logs SET status='success', file_name=?, rows_downloaded=?, "
        "rows_imported=?, gaps_found=?, error_message=?, finished_at=? WHERE id=?",
        {file_name, std::to_string(stats.rows_downloaded),
         std::to_string(stats.rows_imported), std::to_string(gaps),
         warn_join.empty() ? std::optional<std::string>(std::nullopt)
                           : std::optional<std::string>(warn_join),
         util::format_db(util::now_utc()), std::to_string(log_id)});
    db.exec_params(
        "UPDATE external_databases SET last_synced_at=?, last_status='success', "
        "last_error=NULL, last_rows_imported=? WHERE id=?",
        {util::format_db(util::now_utc()), std::to_string(stats.rows_imported),
         std::to_string(db_id)});
    db.commit();
    return *load_log(db, log_id);
}

nlohmann::json sync_result_json(const db::Row &log) {
    nlohmann::json out;
    out["log"] = log_json(log);
    out["rows_downloaded"] = sql::cell_int(log, 5).value_or(0);
    out["rows_imported"] = sql::cell_int(log, 6).value_or(0);
    out["gaps_found"] = sql::cell_int(log, 7).value_or(0);
    out["status"] = sql::cell_str(log, 3).value_or("failed");
    out["error_message"] = j_str(sql::cell_str(log, 8));
    return out;
}

}  // namespace

void ExternalController::listSources(const drogon::HttpRequestPtr &req,
                                     std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             std::string("SELECT ") + kSrcCols +
                 " FROM external_sources ORDER BY id DESC LIMIT ? OFFSET ?",
             {std::to_string(limit), std::to_string(skip)}))
        out.push_back(src_json(r));
    callback(json_response(200, out));
}

void ExternalController::createSource(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string name, base_url, login_url, username, password;
        std::string username_selector = "input[name='username']";
        std::string password_selector = "input[name='password']";
        std::string submit_selector = "button[type='submit']";
        std::optional<std::string> login_success_selector;
        bool is_enabled = true;
        bool ok = val::req_string(*body, "name", name, problems);
        ok = val::req_string(*body, "base_url", base_url, problems) && ok;
        ok = val::req_string(*body, "login_url", login_url, problems) && ok;
        ok = val::req_string(*body, "username", username, problems) && ok;
        ok = val::req_string(*body, "password", password, problems) && ok;
        ok = val::def_string(*body, "username_selector", "input[name='username']",
                             username_selector, problems) &&
             ok;
        ok = val::def_string(*body, "password_selector", "input[name='password']",
                             password_selector, problems) &&
             ok;
        ok = val::def_string(*body, "submit_selector", "button[type='submit']",
                             submit_selector, problems) &&
             ok;
        ok = val::opt_string(*body, "login_success_selector", 300, login_success_selector,
                             problems) &&
             ok;
        ok = val::def_bool(*body, "is_enabled", true, is_enabled, problems) && ok;
        if (!ok) return problems_response(problems);
        try {
            ssrf::validate_public_url(base_url, "base_url");
            ssrf::validate_public_url(login_url, "login_url");
        } catch (const std::invalid_argument &e) {
            return error_response(400, e.what());
        }
        AppContext &ctx = app_context();
        std::string enc = crypto::encrypt_secret(password, ctx.settings.secret_key);
        auto now = util::format_db(util::now_utc());
        ctx.db->exec_params(
            "INSERT INTO external_sources (name, base_url, login_url, username, "
            "password_encrypted, username_selector, password_selector, submit_selector, "
            "login_success_selector, is_enabled, status, created_at, updated_at) "
            "VALUES (?,?,?,?,?,?,?,?,?,?,?, ?,?)",
            {name, base_url, login_url, username, enc, username_selector, password_selector,
             submit_selector, login_success_selector, is_enabled ? "1" : "0", "untested",
             now, now});
        ctx.db->commit();
        auto row = load_src(*ctx.db, ctx.db->last_insert_rowid());
        if (!row) return error_response(500, "Failed to create source");
        return json_response(201, src_json(*row));
    });
}

void ExternalController::getSource(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                   const std::string &source_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(source_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto row = load_src(*ctx.db, id);
    if (!row) return callback(error_response(404, "Source not found"));
    callback(json_response(200, src_json(*row)));
}

void ExternalController::updateSource(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &source_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(source_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> name, base_url, login_url, username,
            password, username_selector, password_selector, submit_selector,
            login_success_selector;
        std::optional<std::optional<bool>> is_enabled;
        bool ok = patch_opt_string(*body, "name", name, problems);
        ok = patch_opt_string(*body, "base_url", base_url, problems) && ok;
        ok = patch_opt_string(*body, "login_url", login_url, problems) && ok;
        ok = patch_opt_string(*body, "username", username, problems) && ok;
        ok = patch_opt_string(*body, "password", password, problems) && ok;
        ok = patch_opt_string(*body, "username_selector", username_selector, problems) && ok;
        ok = patch_opt_string(*body, "password_selector", password_selector, problems) && ok;
        ok = patch_opt_string(*body, "submit_selector", submit_selector, problems) && ok;
        ok = patch_opt_string(*body, "login_success_selector", login_success_selector,
                              problems) &&
             ok;
        ok = patch_opt_bool(*body, "is_enabled", is_enabled, problems) && ok;
        if (!ok) return problems_response(problems);
        // SSRF check on the new URLs only.
        try {
            if (base_url && *base_url) ssrf::validate_public_url(**base_url, "base_url");
            if (login_url && *login_url) ssrf::validate_public_url(**login_url, "login_url");
        } catch (const std::invalid_argument &e) {
            return error_response(400, e.what());
        }
        AppContext &ctx = app_context();
        auto row = load_src(*ctx.db, id);
        if (!row) return error_response(404, "Source not found");
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        auto add = [&](const std::string &col,
                       const std::optional<std::optional<std::string>> &v) {
            if (v) sets.emplace_back(col, *v);
        };
        add("name", name);
        add("base_url", base_url);
        add("login_url", login_url);
        add("username", username);
        add("username_selector", username_selector);
        add("password_selector", password_selector);
        add("submit_selector", submit_selector);
        add("login_success_selector", login_success_selector);
        if (is_enabled)
            sets.emplace_back("is_enabled", **is_enabled ? "1" : "0");
        if (password && *password && !(*password)->empty())
            sets.emplace_back("password_encrypted",
                              crypto::encrypt_secret(**password, ctx.settings.secret_key));
        if (!sets.empty()) {
            std::string sql = "UPDATE external_sources SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += ", updated_at = ? WHERE id = ?";
            params.push_back(util::format_db(util::now_utc()));
            params.push_back(std::to_string(id));
            ctx.db->exec_params(sql, params);
            ctx.db->commit();
        }
        row = load_src(*ctx.db, id);
        return json_response(200, src_json(*row));
    });
}

void ExternalController::deleteSource(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &source_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(source_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_src(*ctx.db, id)) return error_response(404, "Source not found");
        ctx.db->exec_params("DELETE FROM external_databases WHERE source_id = ?",
                            {std::to_string(id)});
        ctx.db->exec_params("DELETE FROM external_sources WHERE id = ?",
                            {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void ExternalController::testLogin(const drogon::HttpRequestPtr &req,
                                   std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                   const std::string &source_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(source_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto src = load_src(*ctx.db, id);
        if (!src) return error_response(404, "Source not found");
        std::string password;
        auto enc = sql::cell_str(*src, 5).value_or("");
        if (!enc.empty()) {
            auto dec = crypto::decrypt_secret(enc, ctx.settings.secret_key);
            if (!dec) return error_response(400, "数据源密码解密失败（SECRET_KEY 可能已轮换，请重新录入密码）");
            password = *dec;
        }
        CurlSession sess;
        std::string hint;
        std::string login_err = http_login(sess, *src, password, hint);
        auto now = util::format_db(util::now_utc());
        if (!login_err.empty()) {
            ctx.db->exec_params(
                "UPDATE external_sources SET status='login_failed', last_error=? WHERE id=?",
                {login_err, std::to_string(id)});
            ctx.db->commit();
            return error_response(400, login_err);
        }
        ctx.db->exec_params(
            "UPDATE external_sources SET status='ok', last_login_at=?, last_error=NULL "
            "WHERE id=?",
            {now, std::to_string(id)});
        ctx.db->commit();
        nlohmann::json out;
        out["status"] = "ok";
        out["message"] = "登录「" + sql::cell_str(*src, 1).value_or("") + "」成功";
        return json_response(200, out);
    });
}

void ExternalController::listDatabases(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string source_id = req->getParameter("source_id");
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kDbCols + " FROM external_databases";
    db::Params params;
    if (!source_id.empty()) {
        sql += " WHERE source_id = ?";
        params.push_back(source_id);
    }
    sql += " ORDER BY id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(db_json(r));
    callback(json_response(200, out));
}

void ExternalController::createDatabase(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t source_id = 0;
        std::string name, list_url;
        std::string download_selector = "text=下载", data_format = "csv";
        std::optional<nlohmann::json> pre_download_steps;
        std::optional<std::string> device_code_column, component_column, time_column,
            value_column, default_device_code, default_component_name;
        std::optional<int64_t> refresh_interval_minutes;
        bool auto_refresh_enabled = false, is_enabled = true;
        int64_t expected_interval_minutes = 60;
        bool ok = val::req_int(*body, "source_id", source_id, problems);
        ok = val::req_string(*body, "name", name, problems) && ok;
        ok = val::req_string(*body, "list_url", list_url, problems) && ok;
        ok = val::def_string(*body, "download_selector", "text=下载", download_selector,
                             problems) &&
             ok;
        if (body->contains("pre_download_steps") && !body->at("pre_download_steps").is_null()) {
            if (!body->at("pre_download_steps").is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "pre_download_steps"),
                                 "Input should be a valid list",
                                 body->at("pre_download_steps"));
                ok = false;
            } else {
                pre_download_steps = body->at("pre_download_steps");
            }
        }
        ok = val::def_string(*body, "data_format", "csv", data_format, problems) && ok;
        ok = val::opt_string(*body, "device_code_column", 100, device_code_column, problems) &&
             ok;
        ok = val::opt_string(*body, "component_column", 100, component_column, problems) && ok;
        ok = val::opt_string(*body, "time_column", 100, time_column, problems) && ok;
        ok = val::opt_string(*body, "value_column", 100, value_column, problems) && ok;
        ok = val::opt_string(*body, "default_device_code", 50, default_device_code, problems) &&
             ok;
        ok = val::opt_string(*body, "default_component_name", 100, default_component_name,
                             problems) &&
             ok;
        ok = val::def_bool(*body, "auto_refresh_enabled", false, auto_refresh_enabled,
                           problems) &&
             ok;
        ok = val::opt_int(*body, "refresh_interval_minutes", refresh_interval_minutes,
                          problems) &&
             ok;
        ok = val::def_int(*body, "expected_interval_minutes", 60, expected_interval_minutes,
                          problems) &&
             ok;
        ok = val::def_bool(*body, "is_enabled", true, is_enabled, problems) && ok;
        if (!ok) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_src(*ctx.db, source_id)) return error_response(404, "Source not found");
        try {
            ssrf::validate_public_url(list_url, "list_url");
        } catch (const std::invalid_argument &e) {
            return error_response(400, e.what());
        }
        ctx.db->exec_params(
            "INSERT INTO external_databases (source_id, name, list_url, download_selector, "
            "pre_download_steps, data_format, device_code_column, component_column, "
            "time_column, value_column, default_device_code, default_component_name, "
            "auto_refresh_enabled, refresh_interval_minutes, expected_interval_minutes, "
            "is_enabled, last_status, last_rows_imported, created_at) "
            "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            {std::to_string(source_id), name, list_url, download_selector,
             pre_download_steps ? std::optional<std::string>(pre_download_steps->dump())
                                : std::nullopt,
             data_format, device_code_column, component_column, time_column, value_column,
             default_device_code, default_component_name,
             auto_refresh_enabled ? "1" : "0",
             refresh_interval_minutes
                 ? std::optional<std::string>(std::to_string(*refresh_interval_minutes))
                 : std::nullopt,
             std::to_string(expected_interval_minutes), is_enabled ? "1" : "0", "never_run",
             "0", util::format_db(util::now_utc())});
        ctx.db->commit();
        auto row = load_db(*ctx.db, ctx.db->last_insert_rowid());
        if (!row) return error_response(500, "Failed to create database");
        return json_response(201, db_json(*row));
    });
}

void ExternalController::getDatabase(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(database_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto row = load_db(*ctx.db, id);
    if (!row) return callback(error_response(404, "Database not found"));
    callback(json_response(200, db_json(*row)));
}

void ExternalController::updateDatabase(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(database_id, id, problems)) return problems_response(problems);
        auto body = parse_body(req, err);
        if (!body) return err;
        std::optional<std::optional<std::string>> name, list_url, download_selector,
            data_format, device_code_column, component_column, time_column, value_column,
            default_device_code, default_component_name;
        std::optional<std::optional<int64_t>> refresh_interval_minutes,
            expected_interval_minutes;
        std::optional<std::optional<bool>> auto_refresh_enabled, is_enabled;
        std::optional<std::optional<nlohmann::json>> pre_download_steps;
        bool ok = patch_opt_string(*body, "name", name, problems);
        ok = patch_opt_string(*body, "list_url", list_url, problems) && ok;
        ok = patch_opt_string(*body, "download_selector", download_selector, problems) && ok;
        ok = patch_opt_string(*body, "data_format", data_format, problems) && ok;
        ok = patch_opt_string(*body, "device_code_column", device_code_column, problems) && ok;
        ok = patch_opt_string(*body, "component_column", component_column, problems) && ok;
        ok = patch_opt_string(*body, "time_column", time_column, problems) && ok;
        ok = patch_opt_string(*body, "value_column", value_column, problems) && ok;
        ok = patch_opt_string(*body, "default_device_code", default_device_code, problems) &&
             ok;
        ok = patch_opt_string(*body, "default_component_name", default_component_name,
                              problems) &&
             ok;
        ok = patch_opt_int(*body, "refresh_interval_minutes", refresh_interval_minutes,
                           problems) &&
             ok;
        ok = patch_opt_int(*body, "expected_interval_minutes", expected_interval_minutes,
                           problems) &&
             ok;
        ok = patch_opt_bool(*body, "auto_refresh_enabled", auto_refresh_enabled, problems) &&
             ok;
        ok = patch_opt_bool(*body, "is_enabled", is_enabled, problems) && ok;
        if (body->contains("pre_download_steps")) {
            if (body->at("pre_download_steps").is_null()) {
                pre_download_steps = std::optional<nlohmann::json>(std::nullopt);
            } else if (!body->at("pre_download_steps").is_array()) {
                val::add_problem(problems, "list_type", val::loc("body", "pre_download_steps"),
                                 "Input should be a valid list",
                                 body->at("pre_download_steps"));
                ok = false;
            } else {
                pre_download_steps =
                    std::optional<nlohmann::json>(body->at("pre_download_steps"));
            }
        }
        if (!ok) return problems_response(problems);
        try {
            if (list_url && *list_url) ssrf::validate_public_url(**list_url, "list_url");
        } catch (const std::invalid_argument &e) {
            return error_response(400, e.what());
        }
        AppContext &ctx = app_context();
        auto row = load_db(*ctx.db, id);
        if (!row) return error_response(404, "Database not found");
        std::vector<std::pair<std::string, std::optional<std::string>>> sets;
        auto add = [&](const std::string &col,
                       const std::optional<std::optional<std::string>> &v) {
            if (v) sets.emplace_back(col, *v);
        };
        add("name", name);
        add("list_url", list_url);
        add("download_selector", download_selector);
        add("data_format", data_format);
        add("device_code_column", device_code_column);
        add("component_column", component_column);
        add("time_column", time_column);
        add("value_column", value_column);
        add("default_device_code", default_device_code);
        add("default_component_name", default_component_name);
        auto add_int = [&](const std::string &col,
                           const std::optional<std::optional<int64_t>> &v) {
            if (v)
                sets.emplace_back(col, *v ? std::optional<std::string>(std::to_string(**v))
                                          : std::nullopt);
        };
        add_int("refresh_interval_minutes", refresh_interval_minutes);
        add_int("expected_interval_minutes", expected_interval_minutes);
        if (auto_refresh_enabled)
            sets.emplace_back("auto_refresh_enabled", **auto_refresh_enabled ? "1" : "0");
        if (is_enabled) sets.emplace_back("is_enabled", **is_enabled ? "1" : "0");
        if (pre_download_steps)
            sets.emplace_back("pre_download_steps",
                              **pre_download_steps
                                  ? std::optional<std::string>((*pre_download_steps)->dump())
                                  : std::nullopt);
        if (!sets.empty()) {
            std::string sql = "UPDATE external_databases SET ";
            db::Params params;
            for (size_t i = 0; i < sets.size(); ++i) {
                if (i) sql += ", ";
                sql += sets[i].first + " = ?";
                params.push_back(sets[i].second);
            }
            sql += " WHERE id = ?";
            params.push_back(std::to_string(id));
            ctx.db->exec_params(sql, params);
            ctx.db->commit();
        }
        row = load_db(*ctx.db, id);
        return json_response(200, db_json(*row));
    });
}

void ExternalController::deleteDatabase(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(database_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        if (!load_db(*ctx.db, id)) return error_response(404, "Database not found");
        ctx.db->exec_params("DELETE FROM external_databases WHERE id = ?",
                            {std::to_string(id)});
        ctx.db->commit();
        return no_content_response();
    });
}

void ExternalController::refreshDatabase(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(database_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto row = load_db(*ctx.db, id);
        if (!row) return error_response(404, "Database not found");
        db::Row log = run_sync(*ctx.db, *row, "manual");
        return json_response(200, sync_result_json(log));
    });
}

void ExternalController::listLogs(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                  const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0, skip = 0, limit = 50;
    if (!path_id(database_id, id, problems)) return callback(problems_response(problems));
    if (!query_page(req, 50, skip, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             std::string("SELECT ") + kLogCols +
                 " FROM external_sync_logs WHERE database_id = ? ORDER BY id DESC LIMIT ? "
                 "OFFSET ?",
             {std::to_string(id), std::to_string(limit), std::to_string(skip)}))
        out.push_back(log_json(r));
    callback(json_response(200, out));
}

void ExternalController::listContinuity(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0, skip = 0, limit = 100;
    if (!path_id(database_id, id, problems)) return callback(problems_response(problems));
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    AppContext &ctx = app_context();
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(
             std::string("SELECT ") + kGapCols +
                 " FROM data_continuity_gaps WHERE database_id = ? ORDER BY gap_start DESC "
                 "LIMIT ? OFFSET ?",
             {std::to_string(id), std::to_string(limit), std::to_string(skip)}))
        out.push_back(gap_json(r));
    callback(json_response(200, out));
}

void ExternalController::listGaps(const drogon::HttpRequestPtr &req,
                                  std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 100;
    if (!query_page(req, 100, skip, limit, problems))
        return callback(problems_response(problems));
    std::string device_id = req->getParameter("device_id");
    std::string resolved = req->getParameter("resolved");
    bool resolved_val = false;
    if (!resolved.empty()) {
        if (!query_bool_param(req, "resolved", false, resolved_val, problems))
            return callback(problems_response(problems));
    }
    AppContext &ctx = app_context();
    std::string sql = std::string("SELECT ") + kGapCols + " FROM data_continuity_gaps";
    db::Params params;
    std::vector<std::string> conds;
    if (!device_id.empty()) {
        conds.push_back("device_id = ?");
        params.push_back(device_id);
    }
    if (!resolved.empty()) {
        conds.push_back("resolved = ?");
        params.push_back(resolved_val ? "1" : "0");
    }
    if (!conds.empty()) {
        sql += " WHERE ";
        for (size_t i = 0; i < conds.size(); ++i) {
            if (i) sql += " AND ";
            sql += conds[i];
        }
    }
    sql += " ORDER BY gap_start DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : ctx.db->query(sql, params)) out.push_back(gap_json(r));
    callback(json_response(200, out));
}

void ExternalController::resolveGap(const drogon::HttpRequestPtr &req,
                                    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
                                    const std::string &gap_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "communication.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!path_id(gap_id, id, problems)) return problems_response(problems);
        AppContext &ctx = app_context();
        auto gap = ctx.db->query_one(std::string("SELECT ") + kGapCols +
                                         " FROM data_continuity_gaps WHERE id = ?",
                                     {std::to_string(id)});
        if (!gap) return error_response(404, "Gap not found");
        ctx.db->exec_params("UPDATE data_continuity_gaps SET resolved = 1 WHERE id = ?",
                            {std::to_string(id)});
        ctx.db->commit();
        gap = ctx.db->query_one(std::string("SELECT ") + kGapCols +
                                    " FROM data_continuity_gaps WHERE id = ?",
                                {std::to_string(id)});
        return json_response(200, gap_json(*gap));
    });
}

void ExternalController::databaseHealth(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &database_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!path_id(database_id, id, problems)) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    auto row = load_db(*ctx.db, id);
    if (!row) return callback(error_response(404, "Database not found"));
    callback(json_response(200, health::database_health(*ctx.db, *row)));
}

void ExternalController::dataCoverage(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "ext", err)) return callback(err);
    nlohmann::json problems = nlohmann::json::array();
    std::string comp = req->getParameter("component_name");
    int64_t device_id = 0, hours = 168, expected = 60;
    bool ok = val::query_int(req, "device_id", std::nullopt, std::nullopt, std::nullopt,
                             device_id, problems, true);
    if (comp.empty()) {
        val::missing(problems, "query", "component_name", nlohmann::json(nullptr));
        ok = false;
    }
    ok = val::query_int(req, "hours", 168, 1, 24 * 365, hours, problems) && ok;
    ok = val::query_int(req, "expected_interval_minutes", 60, 1, std::nullopt, expected,
                        problems) &&
         ok;
    if (!ok) return callback(problems_response(problems));
    AppContext &ctx = app_context();
    callback(json_response(200, health::coverage_summary(*ctx.db, device_id, comp,
                                                         static_cast<int>(expected),
                                                         static_cast<int>(hours))));
}

}  // namespace aims::http
