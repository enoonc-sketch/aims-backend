// Shared table-import engine — mirrors app/services/table_import.py +
// app/services/upload_security.py (read_upload / inspect_table_bytes).
//
// Used by every stage-4 /import endpoint (devices, tags, gateways, assets,
// lab samples, work orders, measurements, analysis, knowledge) and by the
// .xlsx template downloads (build_excel_template). CSV is fully supported;
// .xlsx is read via the zip/sharedStrings/sheet XML path (deflate via zlib)
// and written as a minimal stored-entry workbook, like the stage-3
// knowledge template builder. .xls (legacy BIFF) has no reader on either
// side without xlrd, so it reports the same "missing engine" ValueError
// shape as Python.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <drogon/drogon.h>
#include <nlohmann/json.hpp>

namespace aims::tbl {

inline constexpr int64_t kMaxUploadBytes = 20 * 1024 * 1024;
inline constexpr int kMaxImportRows = 500000;
inline constexpr int kMaxImportCols = 500;

// One parsed table: header row + data rows (all cells as strings).
struct TableData {
    std::vector<std::string> headers;
    std::vector<std::vector<std::string>> rows;
};

// --- text helpers -----------------------------------------------------------
std::string lower_ascii(std::string s);
std::string trim_str(const std::string &s);
bool valid_utf8(const std::string &s);
size_t codepoint_count(const std::string &s);
std::string first_n_codepoints(const std::string &s, size_t n);
std::string xml_escape(const std::string &s);
std::string percent_encode_utf8(const std::string &s);
std::string sanitize_filename(const std::string &name);

// --- zip (stored entries only on write; stored + deflate on read) ----------
uint32_t crc32_of(const std::string &data);
std::string build_zip(const std::vector<std::pair<std::string, std::string>> &entries);
// Returns false + err on a bad container / zip bomb limits.
bool read_zip(const std::string &raw, std::map<std::string, std::string> &entries,
              std::string &err);

// --- CSV --------------------------------------------------------------------
bool decode_csv_bytes(const std::string &raw, std::string &text);
std::vector<std::vector<std::string>> parse_csv(const std::string &text);

// Parse an uploaded CSV/XLSX file. On failure returns false and sets err to
// the ValueError-style message the Python endpoint returns as HTTP 400.
bool read_table(const std::string &raw, const std::string &filename, TableData &out,
                std::string &err);

// --- column auto-detection (table_import.detect_columns) --------------------
using ImportSpec = std::vector<std::pair<std::string, std::vector<std::string>>>;
// field -> actual header name, for every field found.
std::map<std::string, std::string> detect_columns(
    const std::vector<std::string> &headers, const ImportSpec &spec);
std::optional<std::string> pick_column(const std::vector<std::string> &headers,
                                       const std::vector<std::string> &candidates);

// --- cell cleaning (table_import.clean_*) ------------------------------------
std::optional<std::string> clean_str(const std::optional<std::string> &v);
std::optional<double> clean_number(const std::optional<std::string> &v);
std::optional<int64_t> clean_int(const std::optional<std::string> &v);
// "YYYY-MM-DD" or nullopt.
std::optional<std::string> clean_date(const std::optional<std::string> &v);
// "YYYY-MM-DD HH:MM:SS[.ffffff]" (DB wall time) or nullopt.
std::optional<std::string> clean_datetime(const std::optional<std::string> &v);

// Fetch a raw cell for `field` from a data row, or nullopt when the field's
// column was not detected.
std::optional<std::string> row_value(const std::vector<std::string> &row,
                                     const std::map<std::string, size_t> &col_idx,
                                     const std::map<std::string, std::string> &detected,
                                     const std::string &field);

// --- .xlsx template (table_import.build_excel_template) ---------------------
std::string build_xlsx_template(const std::vector<std::string> &headers,
                                const std::vector<std::vector<std::string>> &example_rows);

// --- multipart --------------------------------------------------------------
// Extract one uploaded file from a multipart request. Returns false + a
// ready-to-send error response on parse failure / missing file / bad ext.
struct UploadedFile {
    std::string filename;  // sanitised
    std::string ext;       // lower-case, no dot
    std::string raw;
};
bool get_upload_file(const drogon::HttpRequestPtr &req, const std::string &field,
                     UploadedFile &out, drogon::HttpResponsePtr &err_out,
                     const std::vector<std::string> &allowed_exts = {"csv", "xlsx", "xls"});
// Form (non-file) fields of a multipart request, e.g. device_id / name.
std::map<std::string, std::string> multipart_params(const drogon::HttpRequestPtr &req);

// --- TableImportResult JSON ---------------------------------------------------
nlohmann::json import_result(const std::string &file_name, int row_count,
                             const std::map<std::string, std::string> &detected,
                             int inserted, int updated, int skipped,
                             const std::vector<std::string> &warnings);

}  // namespace aims::tbl
