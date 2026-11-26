// KnowledgeController — see knowledge_controller.h.
#include "controllers/knowledge_controller.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#ifndef _WIN32
#include <iconv.h>
#endif

#include <drogon/MultiPart.h>

#include "audit_api.h"
#include "controller_common.h"
#include "controllers/validate.h"
#include "rag.h"
#include "sql_util.h"
#include "ts_profiler.h"

namespace aims::http {
namespace {

constexpr int64_t kMaxUploadBytes = 20 * 1024 * 1024;
constexpr int kMaxImportRows = 500000;

drogon::HttpResponsePtr problems_response(const nlohmann::json &problems) {
    return json_response(422, nlohmann::json{{"detail", problems}});
}

template <typename F>
void mutating(const drogon::HttpRequestPtr &req,
              std::function<void(const drogon::HttpResponsePtr &)> &&callback, F &&impl) {
    auto t0 = std::chrono::steady_clock::now();
    std::optional<int64_t> uid;
    auto resp = impl(uid);
    audit_api_request(req, uid, static_cast<int>(resp->getStatusCode()), t0);
    callback(resp);
}

std::string lower_ascii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim_str(const std::string &s) { return sql::trim_ascii(s); }

// --- document / chunk JSON builders ---
constexpr const char *kDocCols =
    "id, title, doc_type, file_path, device_model_id, uploaded_by, status, created_at";
constexpr const char *kChunkCols =
    "id, document_id, chunk_index, content, device_family, device_model, component, "
    "alarm_code, fault_type, symptom, cause, solution, document_source, "
    "document_version, applicable_condition, authority_weight, is_active, created_at";

nlohmann::json doc_out(const db::Row &r) {
    nlohmann::json out;
    auto str_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(*r[i]) : nlohmann::json(nullptr);
    };
    auto int_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(std::stoll(*r[i])) : nlohmann::json(nullptr);
    };
    out["id"] = std::stoll(*r[0]);
    out["title"] = str_or_null(1);
    out["doc_type"] = str_or_null(2);
    out["file_path"] = str_or_null(3);
    out["device_model_id"] = int_or_null(4);
    out["uploaded_by"] = int_or_null(5);
    out["status"] = str_or_null(6);
    out["created_at"] = r[7] ? nlohmann::json(sql::iso_from_db(*r[7]) + "+00:00")
                             : nlohmann::json(nullptr);
    return out;
}

nlohmann::json chunk_out(const db::Row &r) {
    nlohmann::json out;
    auto str_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(*r[i]) : nlohmann::json(nullptr);
    };
    auto int_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(std::stoll(*r[i])) : nlohmann::json(nullptr);
    };
    auto dbl_or_null = [&](size_t i) -> nlohmann::json {
        return r[i] ? nlohmann::json(std::stod(*r[i])) : nlohmann::json(nullptr);
    };
    out["id"] = std::stoll(*r[0]);
    out["document_id"] = std::stoll(*r[1]);
    out["chunk_index"] = r[2] ? std::stoi(*r[2]) : 0;
    out["content"] = str_or_null(3);
    out["device_family"] = str_or_null(4);
    out["device_model"] = str_or_null(5);
    out["component"] = str_or_null(6);
    out["alarm_code"] = str_or_null(7);
    out["fault_type"] = str_or_null(8);
    out["symptom"] = str_or_null(9);
    out["cause"] = str_or_null(10);
    out["solution"] = str_or_null(11);
    out["document_source"] = str_or_null(12);
    out["document_version"] = str_or_null(13);
    out["applicable_condition"] = str_or_null(14);
    out["authority_weight"] = dbl_or_null(15);
    out["is_active"] = int_or_null(16);
    out["created_at"] = r[17] ? nlohmann::json(sql::iso_from_db(*r[17]) + "+00:00")
                              : nlohmann::json(nullptr);
    return out;
}

// --- UTF-8 validation / GBK decoding (table_import.read_table) ---------
bool valid_utf8(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 0;
        uint32_t cp = 0;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            len = 1;
            cp = c & 0x1F;
            if (cp < 2) return false;
        } else if ((c & 0xF0) == 0xE0) {
            len = 2;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 3;
            cp = c & 0x07;
            if (cp > 4) return false;
        } else {
            return false;
        }
        if (i + len >= s.size()) return false;
        for (size_t j = 1; j <= len; ++j) {
            unsigned char cc = static_cast<unsigned char>(s[i + j]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((len == 2 && cp < 0x800) || (len == 3 && cp < 0x10000) || cp > 0x10FFFF)
            return false;
        i += len + 1;
    }
    return true;
}

#ifndef _WIN32
bool gbk_to_utf8(const std::string &in, std::string &out) {
    iconv_t cd = iconv_open("UTF-8", "GBK");
    if (cd == reinterpret_cast<iconv_t>(-1)) return false;
    size_t in_left = in.size();
    char *in_ptr = const_cast<char *>(in.data());
    std::string buf(in.size() * 3 + 16, '\0');
    char *out_ptr = buf.data();
    size_t out_left = buf.size();
    size_t rc = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
    iconv_close(cd);
    if (rc == static_cast<size_t>(-1)) return false;
    buf.resize(buf.size() - out_left);
    out = buf;
    return true;
}
#endif

// Decode CSV bytes like pandas read_csv with encodings utf-8-sig -> gbk ->
// utf-8. Returns false when undecodable.
bool decode_csv_bytes(const std::string &raw, std::string &text) {
    std::string s = raw;
    if (s.rfind("\xEF\xBB\xBF", 0) == 0) s = s.substr(3);  // utf-8-sig BOM
    if (valid_utf8(s)) {
        text = s;
        return true;
    }
#ifndef _WIN32
    if (gbk_to_utf8(s, text)) return true;
#endif
    return false;
}

// --- minimal CSV parser (quoted fields, CRLF) --------------------------
// Throws std::runtime_error("Could not parse CSV file: ...") like pandas.
std::vector<std::vector<std::string>> parse_csv(const std::string &text) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> cur;
    std::string field;
    bool in_quotes = false;
    bool field_started = false;
    size_t i = 0;
    auto end_field = [&] {
        cur.push_back(field);
        field.clear();
        field_started = false;
    };
    auto end_row = [&] {
        end_field();
        rows.push_back(cur);
        cur.clear();
    };
    while (i < text.size()) {
        char c = text[i];
        if (in_quotes) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    field += '"';
                    i += 2;
                } else {
                    in_quotes = false;
                    ++i;
                }
            } else {
                field += c;
                ++i;
            }
        } else if (c == '"' && !field_started && field.empty()) {
            in_quotes = true;
            field_started = true;
            ++i;
        } else if (c == ',') {
            end_field();
            ++i;
        } else if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') i += 2;
            else ++i;
            end_row();
        } else if (c == '\n') {
            ++i;
            end_row();
        } else {
            field += c;
            field_started = true;
            ++i;
        }
    }
    if (in_quotes) throw std::runtime_error("Could not parse CSV file: unterminated quote");
    if (!cur.empty() || !field.empty() || field_started) end_row();
    // Drop blank lines (pandas skip_blank_lines=True).
    std::vector<std::vector<std::string>> out;
    for (auto &r : rows) {
        bool all_empty = true;
        for (const auto &f : r)
            if (!trim_str(f).empty()) all_empty = false;
        if (!all_empty) out.push_back(std::move(r));
    }
    return out;
}

// --- column auto-detection (table_import.detect_columns) ----------------
const std::vector<std::pair<std::string, std::vector<std::string>>> kImportSpec = {
    {"title", {"title", "标题", "文档标题", "名称"}},
    {"content", {"content", "内容", "正文", "content_text", "text"}},
    {"doc_type", {"doc_type", "type", "类型", "文档类型"}},
    {"device_family", {"device_family", "设备系列", "系列"}},
    {"device_model", {"device_model", "设备型号", "型号"}},
    {"component", {"component", "部件", "组件", "关键部件"}},
    {"alarm_code", {"alarm_code", "报警代码", "故障代码", "报警码"}},
    {"fault_type", {"fault_type", "故障类别", "故障类型"}},
    {"symptom", {"symptom", "故障现象", "现象"}},
    {"cause", {"cause", "根因", "原因", "根因分析"}},
    {"solution", {"solution", "处置", "维修步骤", "解决方案", "处理方法"}},
    {"document_source", {"document_source", "文档来源", "来源"}},
    {"document_version", {"document_version", "文档版本", "版本"}},
    {"applicable_condition", {"applicable_condition", "适用工况", "工况"}},
};

const std::vector<std::string> kChunkMetaFields = {
    "device_family", "device_model", "component", "alarm_code", "fault_type", "symptom",
    "cause", "solution", "document_source", "document_version", "applicable_condition"};

std::map<std::string, std::string> detect_columns(const std::vector<std::string> &columns) {
    std::map<std::string, std::string> out;
    std::map<std::string, std::string> lower_map;  // lower -> original
    for (const auto &c : columns) lower_map[lower_ascii(trim_str(c))] = c;
    for (const auto &[field, candidates] : kImportSpec) {
        std::string found;
        for (const auto &cand : candidates) {
            auto it = lower_map.find(cand);
            if (it != lower_map.end()) {
                found = it->second;
                break;
            }
        }
        if (found.empty()) {
            for (const auto &cand : candidates) {
                for (const auto &[lc, orig] : lower_map) {
                    if (lc.find(cand) != std::string::npos) {
                        found = orig;
                        break;
                    }
                }
                if (!found.empty()) break;
            }
        }
        if (!found.empty()) out[field] = found;
    }
    return out;
}

std::optional<std::string> clean_str(const std::optional<std::string> &v) {
    if (!v) return std::nullopt;
    std::string s = trim_str(*v);
    if (s.empty() || lower_ascii(s) == "nan") return std::nullopt;
    return s;
}

std::string first_n_codepoints(const std::string &s, size_t n) {
    size_t i = 0, count = 0;
    while (i < s.size() && count < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c < 0x80) ? 1 : (c < 0xE0) ? 2 : (c < 0xF0) ? 3 : 4;
        if (i + len > s.size()) break;
        i += len;
        ++count;
    }
    return s.substr(0, i);
}

size_t codepoint_count(const std::string &s) {
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

// --- minimal .xlsx writer (stored ZIP entries) --------------------------
uint32_t crc32_of(const std::string &data) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char b : data) crc = table[(crc ^ b) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

void zip_put16(std::string &out, uint16_t v) {
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>((v >> 8) & 0xFF);
}
void zip_put32(std::string &out, uint32_t v) {
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>((v >> 8) & 0xFF);
    out += static_cast<char>((v >> 16) & 0xFF);
    out += static_cast<char>((v >> 24) & 0xFF);
}

std::string build_zip(const std::vector<std::pair<std::string, std::string>> &entries) {
    std::string out;
    std::vector<std::tuple<std::string, uint32_t, uint32_t, uint32_t>> central;
    for (const auto &[name, data] : entries) {
        uint32_t offset = static_cast<uint32_t>(out.size());
        uint32_t crc = crc32_of(data);
        out += "PK\x03\x04";
        zip_put16(out, 20);
        zip_put16(out, 0);  // flags
        zip_put16(out, 0);  // method: stored
        zip_put16(out, 0);  // mod time
        zip_put16(out, 0);  // mod date
        zip_put32(out, crc);
        zip_put32(out, static_cast<uint32_t>(data.size()));
        zip_put32(out, static_cast<uint32_t>(data.size()));
        zip_put16(out, static_cast<uint16_t>(name.size()));
        zip_put16(out, 0);
        out += name;
        out += data;
        central.emplace_back(name, crc, static_cast<uint32_t>(data.size()), offset);
    }
    uint32_t cd_offset = static_cast<uint32_t>(out.size());
    for (const auto &[name, crc, size, offset] : central) {
        out += "PK\x01\x02";
        zip_put16(out, 20);
        zip_put16(out, 20);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put32(out, crc);
        zip_put32(out, size);
        zip_put32(out, size);
        zip_put16(out, static_cast<uint16_t>(name.size()));
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put32(out, 0);
        zip_put32(out, offset);
        out += name;
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_offset;
    out += "PK\x05\x06";
    zip_put16(out, 0);
    zip_put16(out, 0);
    zip_put16(out, static_cast<uint16_t>(central.size()));
    zip_put16(out, static_cast<uint16_t>(central.size()));
    zip_put32(out, cd_size);
    zip_put32(out, cd_offset);
    zip_put16(out, 0);
    return out;
}

std::string xml_escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

std::string percent_encode_utf8(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0xF];
        }
    }
    return out;
}

}  // namespace

void KnowledgeController::listDocuments(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "know", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t skip = 0, limit = 50;
    bool ok = val::query_int(req, "skip", 0, 0, std::nullopt, skip, problems);
    ok = val::query_int(req, "limit", 50, 1, 500, limit, problems) && ok;
    if (!ok) return callback(problems_response(problems));
    std::string status = req->getParameter("status");
    std::string sql = "SELECT " + std::string(kDocCols) + " FROM knowledge_documents";
    db::Params params;
    if (!status.empty()) {
        sql += " WHERE status = ?";
        params.push_back(status);
    }
    sql += " ORDER BY id DESC LIMIT ? OFFSET ?";
    params.push_back(std::to_string(limit));
    params.push_back(std::to_string(skip));
    auto rows = ctx.db->query(sql, params);
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : rows) out.push_back(doc_out(r));
    return callback(json_response(200, out));
}

void KnowledgeController::createDocument(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "knowledge.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        std::string title;
        std::optional<std::string> doc_type, file_path;
        std::optional<int64_t> device_model_id, uploaded_by;
        bool ok = val::req_string(*body, "title", title, problems);
        ok = val::optional_string(*body, "doc_type", std::string::npos, doc_type, problems) &&
             ok;
        ok = val::optional_string(*body, "file_path", std::string::npos, file_path, problems) &&
             ok;
        ok = val::opt_int(*body, "device_model_id", device_model_id, problems) && ok;
        ok = val::opt_int(*body, "uploaded_by", uploaded_by, problems) && ok;
        if (!ok) return problems_response(problems);
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params(
            "INSERT INTO knowledge_documents (title, doc_type, file_path, "
            "device_model_id, uploaded_by, status) VALUES (?, ?, ?, ?, ?, 'ready')",
            {title, doc_type, file_path,
             device_model_id ? std::optional<std::string>(std::to_string(*device_model_id))
                             : std::nullopt,
             uploaded_by ? std::optional<std::string>(std::to_string(*uploaded_by))
                         : std::nullopt});
        auto row = ctx.db->query_one("SELECT last_insert_rowid()");
        if (!row || !(*row)[0]) return error_response(500, "Internal Server Error");
        int64_t id = std::stoll(*(*row)[0]);
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        auto saved = ctx.db->query_one("SELECT " + std::string(kDocCols) +
                                           " FROM knowledge_documents WHERE id = ?",
                                       {std::to_string(id)});
        if (!saved) return error_response(500, "Internal Server Error");
        return json_response(201, doc_out(*saved));
    });
}

void KnowledgeController::getDocument(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &doc_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "know", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(doc_id, "doc_id", id, problems))
        return callback(problems_response(problems));
    auto row = ctx.db->query_one("SELECT " + std::string(kDocCols) +
                                     " FROM knowledge_documents WHERE id = ?",
                                 {std::to_string(id)});
    if (!row) return callback(error_response(404, "Document not found"));
    return callback(json_response(200, doc_out(*row)));
}

void KnowledgeController::deleteDocument(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &doc_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "knowledge.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        nlohmann::json problems = nlohmann::json::array();
        int64_t id = 0;
        if (!val::path_int(doc_id, "doc_id", id, problems))
            return problems_response(problems);
        auto row = ctx.db->query_one("SELECT id FROM knowledge_documents WHERE id = ?",
                                     {std::to_string(id)});
        if (!row) return error_response(404, "Document not found");
        db::Transaction tx(*ctx.db);
        ctx.db->exec_params("DELETE FROM knowledge_documents WHERE id = ?",
                            {std::to_string(id)});
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        return no_content_response();
    });
}

void KnowledgeController::importTemplate(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "know", err)) return callback(err);
    // Minimal valid .xlsx: header row + one example row (Sheet1).
    std::vector<std::string> headers = {"标题", "内容", "类型"};
    std::vector<std::string> example = {"色谱仪常见故障",
                                        "色谱仪载气压力过低会导致基线漂移，需检查减压阀与管路密封。",
                                        "SOP"};
    std::vector<std::string> strings = headers;
    strings.insert(strings.end(), example.begin(), example.end());
    std::string shared;
    shared += "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
              "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
              "count=\"6\" uniqueCount=\"6\">";
    for (const auto &s : strings)
        shared += "<si><t>" + xml_escape(s) + "</t></si>";
    shared += "</sst>";
    std::string cols;
    for (size_t c = 0; c < 3; ++c) {
        size_t longest = std::max(codepoint_count(headers[c]), codepoint_count(example[c]));
        cols += "<col min=\"" + std::to_string(c + 1) + "\" max=\"" + std::to_string(c + 1) +
                "\" width=\"" + std::to_string(std::max<size_t>(10, longest + 4)) +
                "\" customWidth=\"1\"/>";
    }
    std::string sheet =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<dimension ref=\"A1:C2\"/><cols>" +
        cols +
        "</cols><sheetData>"
        "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\" t=\"s\"><v>1</v></c>"
        "<c r=\"C1\" t=\"s\"><v>2</v></c></row>"
        "<row r=\"2\"><c r=\"A2\" t=\"s\"><v>3</v></c><c r=\"B2\" t=\"s\"><v>4</v></c>"
        "<c r=\"C2\" t=\"s\"><v>5</v></c></row>"
        "</sheetData></worksheet>";
    std::string bytes = build_zip({
        {"[Content_Types].xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
         "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
         "relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
         "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
         "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
         "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/>"
         "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.styles+xml\"/></Types>"},
        {"_rels/.rels",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/"
         "relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/"
         "officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
         "</Relationships>"},
        {"xl/workbook.xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
         "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
         "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/"
         "relationships\">"
         "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
         "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
         "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>"},
        {"xl/worksheets/sheet1.xml", sheet},
        {"xl/sharedStrings.xml", shared},
        {"xl/styles.xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
         "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
         "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill>"
         "<fill><patternFill patternType=\"gray125\"/></fill></fills>"
         "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
         "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
         "<cellXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellXfs>"
         "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
         "</styleSheet>"},
    });
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setStatusCode(drogon::k200OK);
    resp->setBody(bytes);
    // NOTE: addHeader("Content-Type", ...) is ignored by Drogon — the
    // serialized content type comes from the content-type code/string.
    resp->setContentTypeCode(drogon::CT_CUSTOM);
    resp->setContentTypeString(
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
    resp->addHeader("Content-Disposition",
                    "attachment; filename=\"import_template.xlsx\"; filename*=UTF-8''" +
                        percent_encode_utf8("知识库导入模板.xlsx"));
    return callback(resp);
}

void KnowledgeController::importDocuments(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "knowledge.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        drogon::MultiPartParser parser;
        if (parser.parse(req) != 0)
            return error_response(400, "Could not parse multipart upload");
        auto files = parser.getFilesMap();
        auto it = files.find("file");
        if (it == files.end()) {
            nlohmann::json problems = nlohmann::json::array();
            val::missing(problems, "body", "file", nlohmann::json(nullptr));
            return problems_response(problems);
        }
        std::string filename = it->second.getFileName();
        std::string raw(it->second.fileContent());
        std::string ext;
        {
            auto dot = filename.rfind('.');
            if (dot != std::string::npos) ext = lower_ascii(filename.substr(dot + 1));
        }
        if (ext != "csv" && ext != "xlsx" && ext != "xls")
            return error_response(400, "Only .csv/.xlsx/.xls files are supported");
        if (static_cast<int64_t>(raw.size()) > kMaxUploadBytes)
            return error_response(413, "File too large (max 20 MB)");
        if (ext != "csv")
            return error_response(
                400, ".xlsx/.xls import is not supported by the C++ backend yet (Stage 4 "
                     "file-import work); save the file as .csv and retry.");
        // Parse CSV (utf-8-sig -> gbk -> utf-8).
        std::string text;
        if (!decode_csv_bytes(raw, text))
            return error_response(
                400, "Could not decode CSV file (tried utf-8-sig/gbk/utf-8)");
        std::vector<std::vector<std::string>> rows;
        try {
            rows = parse_csv(text);
        } catch (const std::exception &e) {
            return error_response(400, e.what());
        }
        if (rows.empty())
            return error_response(400, "Could not parse CSV file: no header row");
        std::vector<std::string> header = rows[0];
        size_t ncols = header.size();
        std::vector<std::vector<std::string>> data;
        for (size_t i = 1; i < rows.size(); ++i) {
            if (rows[i].size() > ncols)
                return error_response(
                    400, "Could not parse CSV file: row " + std::to_string(i + 1) +
                             " has more fields than the header");
            auto r = rows[i];
            while (r.size() < ncols) r.push_back("");
            data.push_back(r);
        }
        if (static_cast<int>(data.size()) > kMaxImportRows)
            return error_response(413, "Too many rows (max 500000)");
        if (data.empty()) return error_response(400, "File has no data rows");
        auto columns_detected = detect_columns(header);
        if (!columns_detected.count("content"))
            return error_response(400, "Could not detect required column content (内容/正文)");
        std::map<std::string, size_t> col_idx;
        for (size_t i = 0; i < header.size(); ++i) col_idx[header[i]] = i;
        auto cell = [&](const std::vector<std::string> &row,
                        const std::string &field) -> std::optional<std::string> {
            auto dit = columns_detected.find(field);
            if (dit == columns_detected.end()) return std::nullopt;
            auto iit = col_idx.find(dit->second);
            if (iit == col_idx.end() || iit->second >= row.size()) return std::nullopt;
            return row[iit->second];
        };
        struct ImportRow {
            std::string title;
            std::optional<std::string> doc_type;
            std::string content;
            std::map<std::string, std::string> metadata;
        };
        std::vector<ImportRow> to_insert;
        std::vector<std::string> warnings;
        for (size_t i = 0; i < data.size(); ++i) {
            auto content = clean_str(cell(data[i], "content"));
            if (!content) {
                warnings.push_back("Row " + std::to_string(i + 2) + ": empty content — skipped");
                continue;
            }
            std::string title;
            auto t = clean_str(cell(data[i], "title"));
            if (t) {
                title = *t;
            } else {
                title = first_n_codepoints(*content, 50);
                if (codepoint_count(*content) > 50) title += "…";
            }
            auto doc_type = clean_str(cell(data[i], "doc_type"));
            std::map<std::string, std::string> metadata;
            for (const auto &f : kChunkMetaFields) {
                if (!columns_detected.count(f)) continue;
                auto v = clean_str(cell(data[i], f));
                if (v) metadata[f] = *v;
            }
            to_insert.push_back({title, doc_type, *content, metadata});
        }
        int inserted = 0;
        db::Transaction tx(*ctx.db);
        try {
            std::optional<std::vector<std::vector<float>>> vectors;
            if (!to_insert.empty()) {
                std::vector<std::string> contents;
                for (const auto &r : to_insert) contents.push_back(r.content);
                vectors = rag::embed_texts(*ctx.db, ctx.settings, contents);
            }
            for (size_t idx = 0; idx < to_insert.size(); ++idx) {
                const auto &r = to_insert[idx];
                ctx.db->exec_params(
                    "INSERT INTO knowledge_documents (title, doc_type, status) "
                    "VALUES (?, ?, 'ready')",
                    {r.title, r.doc_type});
                auto id_row = ctx.db->query_one("SELECT last_insert_rowid()");
                if (!id_row || !(*id_row)[0])
                    throw std::runtime_error("failed to insert document");
                int64_t doc_id = std::stoll(*(*id_row)[0]);
                std::vector<std::string> cols = {"document_id", "chunk_index", "content"};
                std::vector<std::optional<std::string>> vals = {
                    std::to_string(doc_id), "0", r.content};
                for (const auto &[k, v] : r.metadata) {
                    cols.push_back(k);
                    vals.push_back(v);
                }
                if (vectors && idx < vectors->size()) {
                    nlohmann::json emb = (*vectors)[idx];
                    cols.push_back("embedding");
                    vals.push_back(emb.dump());
                }
                std::string sql = "INSERT INTO knowledge_chunks (";
                for (size_t c = 0; c < cols.size(); ++c) {
                    if (c) sql += ", ";
                    sql += cols[c];
                }
                sql += ") VALUES (";
                for (size_t c = 0; c < cols.size(); ++c) {
                    if (c) sql += ", ";
                    sql += "?";
                }
                sql += ")";
                ctx.db->exec_params(sql, vals);
                ++inserted;
            }
        } catch (const std::exception &e) {
            return error_response(400, std::string("Import failed while embedding/saving "
                                                   "documents: ") +
                                           e.what());
        }
        if (!tx.commit())
            return error_response(400, "Import failed while embedding/saving documents: "
                                       "commit failed");
        nlohmann::json detected = nlohmann::json::object();
        for (const auto &[k, v] : columns_detected) detected[k] = v;
        nlohmann::json out;
        out["file_name"] = filename;
        out["row_count"] = (int)data.size();
        out["columns_detected"] = detected;
        out["inserted"] = inserted;
        out["updated"] = 0;
        out["skipped"] = (int)data.size() - inserted;
        out["status"] = "done";
        out["warnings"] = warnings;
        return json_response(201, out);
    });
}

void KnowledgeController::createChunk(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    mutating(req, std::move(callback), [&](std::optional<int64_t> &uid) {
        AppContext &ctx = app_context();
        drogon::HttpResponsePtr err;
        auto authed = require_permission(req, "knowledge.write", err);
        if (!authed) return err;
        uid = authed->user.id;
        auto body = parse_body(req, err);
        if (!body) return err;
        nlohmann::json problems = nlohmann::json::array();
        int64_t document_id = 0, chunk_index = 0;
        std::string content;
        std::map<std::string, std::optional<std::string>> meta;
        bool ok = val::req_int(*body, "document_id", document_id, problems);
        if (body->contains("chunk_index") && !(*body)["chunk_index"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "chunk_index", v, problems)) ok = false;
            else chunk_index = v;
        }
        ok = val::req_string(*body, "content", content, problems) && ok;
        for (const auto &f :
             {"device_family", "device_model", "component", "alarm_code", "fault_type",
              "symptom", "cause", "solution", "document_source", "document_version",
              "applicable_condition"}) {
            std::optional<std::string> v;
            ok = val::optional_string(*body, f, std::string::npos, v, problems) && ok;
            meta[f] = v;
        }
        std::optional<double> authority_weight;
        std::optional<int64_t> is_active;
        if (body->contains("authority_weight") && !(*body)["authority_weight"].is_null()) {
            double v = 0;
            if (!val::req_double(*body, "authority_weight", v, problems)) ok = false;
            else authority_weight = v;
        }
        if (body->contains("is_active") && !(*body)["is_active"].is_null()) {
            int64_t v = 0;
            if (!val::req_int(*body, "is_active", v, problems)) ok = false;
            else is_active = v;
        }
        if (!ok) return problems_response(problems);
        auto doc = ctx.db->query_one("SELECT id FROM knowledge_documents WHERE id = ?",
                                     {std::to_string(document_id)});
        if (!doc) return error_response(404, "Document not found");
        std::optional<std::vector<float>> embedding;
        {
            auto vectors = rag::embed_texts(*ctx.db, ctx.settings, {content});
            if (vectors && !vectors->empty()) embedding = (*vectors)[0];
        }
        db::Transaction tx(*ctx.db);
        std::vector<std::string> cols = {"document_id", "chunk_index", "content"};
        std::vector<std::optional<std::string>> vals = {std::to_string(document_id),
                                                        std::to_string(chunk_index), content};
        for (const auto &[k, v] : meta) {
            if (!v) continue;
            cols.push_back(k);
            vals.push_back(*v);
        }
        if (authority_weight) {
            cols.push_back("authority_weight");
            vals.push_back(sql::fmt_double(*authority_weight));
        }
        if (is_active) {
            cols.push_back("is_active");
            vals.push_back(std::to_string(*is_active));
        }
        if (embedding) {
            nlohmann::json emb = *embedding;
            cols.push_back("embedding");
            vals.push_back(emb.dump());
        }
        std::string sql = "INSERT INTO knowledge_chunks (";
        for (size_t c = 0; c < cols.size(); ++c) {
            if (c) sql += ", ";
            sql += cols[c];
        }
        sql += ") VALUES (";
        for (size_t c = 0; c < cols.size(); ++c) {
            if (c) sql += ", ";
            sql += "?";
        }
        sql += ")";
        ctx.db->exec_params(sql, vals);
        auto row = ctx.db->query_one("SELECT last_insert_rowid()");
        if (!row || !(*row)[0]) return error_response(500, "Internal Server Error");
        int64_t id = std::stoll(*(*row)[0]);
        if (!tx.commit()) return error_response(500, "Internal Server Error");
        auto saved = ctx.db->query_one("SELECT " + std::string(kChunkCols) +
                                           " FROM knowledge_chunks WHERE id = ?",
                                       {std::to_string(id)});
        if (!saved) return error_response(500, "Internal Server Error");
        return json_response(201, chunk_out(*saved));
    });
}

void KnowledgeController::listChunks(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback,
    const std::string &doc_id) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    if (!require_page(req, "know", err)) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    int64_t id = 0;
    if (!val::path_int(doc_id, "doc_id", id, problems))
        return callback(problems_response(problems));
    auto rows = ctx.db->query("SELECT " + std::string(kChunkCols) +
                                  " FROM knowledge_chunks WHERE document_id = ? "
                                  "ORDER BY chunk_index",
                              {std::to_string(id)});
    nlohmann::json out = nlohmann::json::array();
    for (const auto &r : rows) out.push_back(chunk_out(r));
    return callback(json_response(200, out));
}

void KnowledgeController::searchKnowledge(
    const drogon::HttpRequestPtr &req,
    std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
    if (auto limited = rate_limit_check(req)) return callback(limited);
    drogon::HttpResponsePtr err;
    auto authed = require_page(req, "know", err);
    if (!authed) return callback(err);
    AppContext &ctx = app_context();
    nlohmann::json problems = nlohmann::json::array();
    std::string q = req->getParameter("q");
    if (q.empty()) {
        val::missing(problems, "query", "q", nlohmann::json(nullptr));
        return callback(problems_response(problems));
    }
    int64_t limit = 10;
    if (!val::query_int(req, "limit", 10, 1, 50, limit, problems))
        return callback(problems_response(problems));
    rag::Filters filters;
    auto param = [&](const char *name) -> std::optional<std::string> {
        std::string raw = req->getParameter(name);
        if (raw.empty()) return std::nullopt;
        return raw;
    };
    filters.device_family = param("device_family");
    filters.device_model = param("device_model");
    filters.component = param("component");
    filters.alarm_code = param("alarm_code");
    std::optional<std::vector<float>> emb;
    {
        auto vectors = rag::embed_texts(*ctx.db, ctx.settings, {q});
        if (vectors && !vectors->empty()) emb = (*vectors)[0];
    }
    auto [hits, trace_id] =
        rag::search_hybrid(*ctx.db, q, (int)limit, emb, filters, authed->user.id);
    nlohmann::json out = nlohmann::json::array();
    for (const auto &[chunk, title, score] : hits) {
        nlohmann::json item;
        item["chunk_id"] = chunk.id;
        item["document_id"] = chunk.document_id;
        item["document_title"] = title;
        item["content"] = chunk.content;
        item["score"] = tsprof::py_round(score, 4);
        item["trace_id"] = trace_id;
        item["document_source"] = chunk.document_source
                                      ? nlohmann::json(*chunk.document_source)
                                      : nlohmann::json(nullptr);
        item["document_version"] = chunk.document_version
                                       ? nlohmann::json(*chunk.document_version)
                                       : nlohmann::json(nullptr);
        item["device_model"] = chunk.device_model ? nlohmann::json(*chunk.device_model)
                                                  : nlohmann::json(nullptr);
        item["component"] = chunk.component ? nlohmann::json(*chunk.component)
                                            : nlohmann::json(nullptr);
        item["alarm_code"] = chunk.alarm_code ? nlohmann::json(*chunk.alarm_code)
                                              : nlohmann::json(nullptr);
        out.push_back(item);
    }
    return callback(json_response(200, out));
}

}  // namespace aims::http
