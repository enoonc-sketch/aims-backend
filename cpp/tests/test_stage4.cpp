// Stage 4 tests: table import engine (CSV/XLSX/detect/clean), Fernet v2,
// SSRF guard, settings registry, data health, PDF text extraction,
// template centre (package round-trip + builtin seeding),
// measurement-import conversion (wide/long), process metrics.
//
// Expectations are hand-computed from the Python semantics the port mirrors
// (table_import.py / crypto_util.py / ssrf_guard.py / settings_registry.py /
// data_health.py / fault_pdf.py / template_center.py / measurements.py /
// metrics.py); no fixture data is invented beyond what the tests seed.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include "config.h"
#include "crypto_fernet.h"
#include "data_health.h"
#include "db.h"
#include "measurement_import.h"
#include "metrics.h"
#include "migrate.h"
#include "pdf_text.h"
#include "seeds.h"
#include "settings_registry.h"
#include "sql_util.h"
#include "ssrf_guard.h"
#include "table_import.h"
#include "template_center.h"
#include "util_time.h"

using namespace aims;
namespace fs = std::filesystem;

namespace {

std::string tmp_dir() {
    std::string base =
        (fs::temp_directory_path() / "aims_stage4_tests").string();
    fs::create_directories(base);
    return base;
}

std::string tmp_db_path(const std::string &name) {
    std::string p = tmp_dir() + "/" + name;
    std::error_code ec;
    fs::remove(p, ec);
    return p;
}

Settings test_settings() {
    Settings s;
    s.secret_key = "TESTSECRETKEY0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCD";
    s.host = "127.0.0.1";
    s.test_admin_default = true;
    s.rate_limit_enabled = false;
    return s;
}

struct DbFixture {
    std::string path;
    std::unique_ptr<db::Db> db;
    Settings settings;
    explicit DbFixture(const std::string &name)
        : path(tmp_db_path(name)), settings(test_settings()) {
        settings.database_url = "sqlite:///" + path;
        db = db::Db::open(settings.database_url);
        EXPECT_TRUE(db != nullptr);
        EXPECT_TRUE(migrate::ensure_schema(*db));
        seeds::init_all(*db, settings);
    }
    ~DbFixture() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

}  // namespace

// ---------------- table import ----------------

TEST(TableImport, ParseCsvQuoted) {
    auto rows = tbl::parse_csv("a,b,c\n\"x,y\",2,\"q\"\"z\"\n,,3\n");
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[1][0], "x,y");
    EXPECT_EQ(rows[1][2], "q\"z");
    EXPECT_EQ(rows[2][0], "");
    EXPECT_EQ(rows[2][2], "3");
}

TEST(TableImport, ReadCsvRoundTrip) {
    tbl::TableData t;
    std::string err;
    ASSERT_TRUE(tbl::read_table("设备编号,设备名称\nDEV-001,色谱仪\n", "d.csv", t, err))
        << err;
    ASSERT_EQ(t.headers.size(), 2u);
    EXPECT_EQ(t.headers[0], "设备编号");
    ASSERT_EQ(t.rows.size(), 1u);
    EXPECT_EQ(t.rows[0][0], "DEV-001");
    // Empty file is a hard error, like Python's read_table.
    tbl::TableData t2;
    EXPECT_FALSE(tbl::read_table("", "empty.csv", t2, err));
}

TEST(TableImport, DetectColumns) {
    tbl::ImportSpec spec = {
        {"device_code", {"device_code", "code", "设备编号"}},
        {"name", {"device_name", "name", "设备名称"}},
    };
    auto det = tbl::detect_columns({"设备编号", "设备名称"}, spec);
    EXPECT_EQ(det["device_code"], "设备编号");
    EXPECT_EQ(det["name"], "设备名称");
    // Substring fallback: "设备" contains the "设备编号" candidate? No —
    // substring matching works the other way: header contains candidate.
    auto det2 = tbl::detect_columns({"xx设备编号yy", "name"}, spec);
    EXPECT_EQ(det2["device_code"], "xx设备编号yy");
    auto det3 = tbl::detect_columns({"foo", "bar"}, spec);
    EXPECT_TRUE(det3.empty());
}

TEST(TableImport, Cleaners) {
    EXPECT_EQ(tbl::clean_str(std::string("  abc  ")), std::optional<std::string>("abc"));
    EXPECT_EQ(tbl::clean_str(std::string("")), std::nullopt);
    EXPECT_EQ(tbl::clean_str(std::string("nan")), std::nullopt);
    ASSERT_TRUE(tbl::clean_number(std::string("1234.5")));
    EXPECT_NEAR(*tbl::clean_number(std::string("1234.5")), 1234.5, 1e-9);
    // pd.to_numeric rejects thousands separators, so does the C++ port.
    EXPECT_EQ(tbl::clean_number(std::string("1,234.5")), std::nullopt);
    EXPECT_EQ(tbl::clean_number(std::string("abc")), std::nullopt);
    ASSERT_TRUE(tbl::clean_int(std::string("42")));
    EXPECT_EQ(*tbl::clean_int(std::string("42")), 42);
    // int(4.5) truncates, like Python's clean_int.
    ASSERT_TRUE(tbl::clean_int(std::string("4.5")));
    EXPECT_EQ(*tbl::clean_int(std::string("4.5")), 4);
    ASSERT_TRUE(tbl::clean_date(std::string("2024-01-02")));
    EXPECT_EQ(*tbl::clean_date(std::string("2024-01-02")), "2024-01-02");
    ASSERT_TRUE(tbl::clean_datetime(std::string("2024-01-02 03:04:05")));
    EXPECT_EQ(*tbl::clean_datetime(std::string("2024-01-02 03:04:05")),
              "2024-01-02 03:04:05");
    EXPECT_EQ(tbl::clean_datetime(std::string("not-a-date")), std::nullopt);
}

TEST(TableImport, XlsxTemplateRoundTrip) {
    std::string xlsx = tbl::build_xlsx_template(
        {"设备编号", "设备名称"}, {{"DEV-001", "色谱仪示例"}});
    ASSERT_FALSE(xlsx.empty());
    EXPECT_EQ(xlsx.substr(0, 2), "PK");
    tbl::TableData t;
    std::string err;
    ASSERT_TRUE(tbl::read_table(xlsx, "t.xlsx", t, err)) << err;
    ASSERT_EQ(t.headers.size(), 2u);
    EXPECT_EQ(t.headers[0], "设备编号");
    ASSERT_EQ(t.rows.size(), 1u);
    EXPECT_EQ(t.rows[0][0], "DEV-001");
    EXPECT_EQ(t.rows[0][1], "色谱仪示例");
}

TEST(TableImport, SanitizeFilename) {
    EXPECT_EQ(tbl::sanitize_filename("../../etc/passwd"), "passwd");
    EXPECT_EQ(tbl::sanitize_filename("a/b\\c.xlsx"), "c.xlsx");
    EXPECT_EQ(tbl::sanitize_filename(""), "upload");
}

// ---------------- Fernet ----------------

TEST(Fernet, RoundTripV2) {
    std::string secret = "TESTSECRETKEY0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCD";
    std::string tok = crypto::encrypt_secret("hunter2", secret);
    ASSERT_FALSE(tok.empty());
    auto plain = crypto::decrypt_secret(tok, secret);
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(*plain, "hunter2");
    // Wrong key and tampered token both fail.
    EXPECT_EQ(crypto::decrypt_secret(tok, "other-secret-0123456789abcdef0123456789"),
              std::nullopt);
    std::string bad = tok;
    bad[bad.size() - 2] = bad[bad.size() - 2] == 'A' ? 'B' : 'A';
    EXPECT_EQ(crypto::decrypt_secret(bad, secret), std::nullopt);
    EXPECT_EQ(crypto::decrypt_secret("not-a-token", secret), std::nullopt);
}

// ---------------- SSRF guard ----------------

TEST(SsrfGuard, PublicUrlValidation) {
    EXPECT_THROW(ssrf::validate_public_url("http://127.0.0.1/admin"),
                 std::invalid_argument);
    EXPECT_THROW(ssrf::validate_public_url("http://10.0.0.5/x"),
                 std::invalid_argument);
    EXPECT_THROW(ssrf::validate_public_url("ftp://example.com/x"),
                 std::invalid_argument);
    EXPECT_THROW(ssrf::validate_public_url("http://metadata.google.internal/"),
                 std::invalid_argument);
    // A public host passes the scheme/host checks (DNS is resolved inside).
 // NOTE: literal public IP, not example.com — a hostname's live DNS
 // answer is not a stable test fixture across environments; see below.
    EXPECT_NO_THROW(ssrf::validate_public_url("https://8.8.8.8/api"));
 // R13 fix (T4/SsrfGuard): this assertion assumed example.com resolves
 // to the CGNAT address 198.18.112.84 in every environment. It did in
 // the sandbox this test was written in, but not on the Windows CI
 // runner (CI #23: example.com resolved to its real public IP there,
 // so validate_public_url correctly did NOT throw — the test's network
 // assumption was wrong, not validate_public_url, which only ever acts
 // on whatever resolve_host() returns). Use a literal private-range IP
 // instead of a hostname, so the case is deterministic everywhere and
 // does not depend on any live DNS answer.
 EXPECT_THROW(ssrf::validate_public_url("https://198.18.112.84/api", "base_url"),
                 std::invalid_argument);
 // The field-prefixed message must still be exactly like Python:
 // "base_url 指向内网/保留地址（198.18.112.84）。…".
    try {
 ssrf::validate_public_url("https://198.18.112.84/api", "base_url");
        FAIL() << "expected SSRFError";
    } catch (const std::invalid_argument &e) {
        EXPECT_NE(std::string(e.what()).find("base_url 指向内网/保留地址"),
                  std::string::npos);
    }
}

// ---------------- settings registry ----------------

TEST(SettingsRegistry, ValidateValue) {
    const auto *def = settings::find_def("data_retention_days");
    ASSERT_NE(def, nullptr);
    EXPECT_EQ(def->def.get<int64_t>(), 365);
    EXPECT_TRUE(settings::validate_value(*def, nlohmann::json(365)).empty());
    EXPECT_FALSE(settings::validate_value(*def, nlohmann::json(0)).empty());
    EXPECT_FALSE(settings::validate_value(*def, nlohmann::json(99999)).empty());
    EXPECT_FALSE(settings::validate_value(*def, nlohmann::json("abc")).empty());
    const auto *choice = settings::find_def("download.mirror_mode");
    ASSERT_NE(choice, nullptr);
    EXPECT_TRUE(settings::validate_value(*choice, nlohmann::json("auto")).empty());
    EXPECT_FALSE(settings::validate_value(*choice, nlohmann::json("bogus")).empty());
    EXPECT_EQ(settings::registry().size(), 14u);
    auto groups = settings::groups();
    EXPECT_EQ(groups.size(), 4u);
    nlohmann::json stored;
    stored["data_retention_days"] = 30;  // typed JSON value (the DB's raw
    // TEXT strings go through the controller's normalize_setting instead)
    auto eff = settings::effective_values(stored);
    EXPECT_EQ(eff["data_retention_days"].get<int64_t>(), 30);
    EXPECT_EQ(eff["ingest.live_window_minutes"].get<int64_t>(), 15);
    std::vector<std::pair<std::string, std::string>> errors;
    std::vector<std::string> ignored;
    nlohmann::json many;
    many["data_retention_days"] = 0;
    many["unknown.key"] = "x";
    settings::validate_many(many, errors, ignored);
    EXPECT_EQ(errors.size(), 1u);
    ASSERT_EQ(ignored.size(), 1u);
    EXPECT_EQ(ignored[0], "unknown.key");
}

// ---------------- data health ----------------

TEST(DataHealth, CoverageSummary) {
    DbFixture fx("health.db");
    auto &db = *fx.db;
    ASSERT_TRUE(db.exec_params(
        "INSERT INTO devices (device_code, name, protocol, status, health_score) "
        "VALUES ('DEV-001','T','Modbus TCP','online',100)",
        {}));
    int64_t dev = db.last_insert_rowid();
    auto now = util::now_utc();
    for (int mins : {50, 30, 5}) {
        auto t = util::add_seconds(now, -mins * 60);
        ASSERT_TRUE(db.exec_params(
            "INSERT INTO measurements (time, device_id, component_name, value, quality) "
            "VALUES (?,?,?,?,?)",
            {util::format_db(t), std::to_string(dev), "Methane", "1.5", "good"}));
    }
    auto out = health::coverage_summary(db, dev, "Methane", 60, 1);
    EXPECT_EQ(out["expected_points"].get<int>(), 1);
    EXPECT_EQ(out["actual_points"].get<int>(), 3);
    EXPECT_DOUBLE_EQ(out["coverage_pct"].get<double>(), 100.0);
    EXPECT_EQ(out["gap_count"].get<int>(), 0);
    EXPECT_FALSE(out["currently_stale"].get<bool>());
    // Empty component: no data at all. With hours=3 the trailing gap
    // (180 min) exceeds 2x the 60-min interval, so it counts as stale.
    auto empty = health::coverage_summary(db, dev, "Nope", 60, 3);
    EXPECT_EQ(empty["actual_points"].get<int>(), 0);
    EXPECT_DOUBLE_EQ(empty["coverage_pct"].get<double>(), 0.0);
    EXPECT_TRUE(empty["currently_stale"].get<bool>());
    EXPECT_EQ(empty["gap_count"].get<int>(), 1);
    EXPECT_DOUBLE_EQ(empty["longest_gap_minutes"].get<double>(), 180.0);
}

TEST(DataHealth, DatabaseHealthNoRuns) {
    DbFixture fx("dbhealth.db");
    auto &db = *fx.db;
    ASSERT_TRUE(db.exec_params(
        "INSERT INTO external_sources (name, base_url, login_url, username, "
        "password_encrypted, username_selector, password_selector, submit_selector, "
        "is_enabled, status) VALUES "
        "('S','https://example.com','https://example.com/login','u','enc','#u','#p',"
        "'#s',1,'ok')",
        {}));
    int64_t src = db.last_insert_rowid();
    ASSERT_TRUE(db.exec_params(
        "INSERT INTO external_databases (source_id, name, list_url, download_selector, "
        "data_format, auto_refresh_enabled, expected_interval_minutes, is_enabled, "
        "last_status, last_rows_imported) VALUES (?,?,'https://example.com/list',"
        "'text=下载','csv',0,60,1,'never_run',0)",
        {std::to_string(src), "DB1"}));
    int64_t dbid = db.last_insert_rowid();
    auto row = db.query_one("SELECT id, name, last_error FROM external_databases WHERE id = ?",
                            {std::to_string(dbid)});
    ASSERT_TRUE(row.has_value());
    auto out = health::database_health(db, *row);
    EXPECT_EQ(out["database_id"].get<int64_t>(), dbid);
    EXPECT_EQ(out["runs_considered"].get<int>(), 0);
    EXPECT_TRUE(out["success_rate_pct"].is_null());
    EXPECT_EQ(out["consecutive_failures"].get<int>(), 0);
    EXPECT_EQ(out["unresolved_gaps"].get<int>(), 0);
}

TEST(DataHealth, LabSampleCoverage) {
    DbFixture fx("labcov.db");
    auto &db = *fx.db;
    ASSERT_TRUE(db.exec_params(
        "INSERT INTO devices (device_code, name, protocol, status, health_score) "
        "VALUES ('DEV-001','T','Modbus TCP','online',100)",
        {}));
    int64_t dev = db.last_insert_rowid();
    auto now = util::now_utc();
    ASSERT_TRUE(db.exec_params(
        "INSERT INTO lab_samples (device_id, component_name, sample_no, lab_value, "
        "online_value, sampled_at) VALUES (?,?,?,?,?,?)",
        {std::to_string(dev), "Methane", "S-1", "1.2", "1.3",
         util::format_db(util::add_seconds(now, -600))}));
    ASSERT_TRUE(db.exec_params(
        "INSERT INTO measurements (time, device_id, component_name, value, quality) "
        "VALUES (?,?,?,?,?)",
        {util::format_db(now), std::to_string(dev), "Methane", "1.3", "good"}));
    auto out = health::lab_sample_coverage(db, dev, "Methane", 30.0);
    EXPECT_EQ(out["sample_count"].get<int>(), 1);
    EXPECT_EQ(out["covered_count"].get<int>(), 1);
    EXPECT_DOUBLE_EQ(out["covered_pct"].get<double>(), 100.0);
}

// ---------------- PDF text ----------------

TEST(PdfText, PlainStream) {
    std::string pdf =
        "%PDF-1.4\n"
        "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
        "2 0 obj << /Type /Pages /Kids [3 0 R] /Count 1 >> endobj\n"
        "3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
        "/Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >> endobj\n"
        "4 0 obj << /Length 44 >> stream\n"
        "BT /F1 12 Tf 72 720 Td (Hello World) Tj ET\n"
        "endstream endobj\n"
        "5 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> endobj\n"
        // Structurally complete: extract_pdf_text requires a startxref
        // pointer (like pypdf). Offsets verified: objects at 9/58/115/241/333,
        // xref at 403; pypdf reads 1 page, "Hello World".
        "xref\n"
        "0 6\n"
        "0000000000 65535 f \n"
        "0000000009 00000 n \n"
        "0000000058 00000 n \n"
        "0000000115 00000 n \n"
        "0000000241 00000 n \n"
        "0000000333 00000 n \n"
        "trailer << /Size 6 /Root 1 0 R >>\n"
        "startxref\n"
        "403\n"
        "%%EOF\n";
    auto got = pdf::extract_pdf_text(pdf);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->pages, 1);
    EXPECT_NE(got->text.find("Hello World"), std::string::npos);
    EXPECT_EQ(got->chars, static_cast<int>(got->text.size()));
    // Not a PDF at all.
    EXPECT_EQ(pdf::extract_pdf_text("just some text"), std::nullopt);
    EXPECT_EQ(pdf::extract_pdf_text(""), std::nullopt);
    // %PDF- header but no xref table: pypdf rejects this at PdfReader init.
    std::string no_xref = pdf.substr(0, pdf.find("xref"));
    EXPECT_EQ(pdf::extract_pdf_text(no_xref), std::nullopt);
}

// ---------------- template centre ----------------

TEST(TemplateCentre, UidRules) {
    EXPECT_TRUE(tpl::valid_uid("tpl-abcdef0123456789"));
    EXPECT_FALSE(tpl::valid_uid("x"));
    EXPECT_FALSE(tpl::valid_uid("bad uid!"));
    std::string uid = tpl::new_uid();
    EXPECT_EQ(uid.rfind("tpl-", 0), 0u);
    EXPECT_EQ(uid.size(), 20u);
    EXPECT_TRUE(tpl::valid_category("仪表管理"));
    EXPECT_FALSE(tpl::valid_category("不存在的分类"));
    EXPECT_EQ(tpl::kCategories.size(), 20u);
    EXPECT_EQ(tpl::builtin_templates().size(), 20u);
}

TEST(TemplateCentre, PackageRoundTrip) {
    nlohmann::json manifest = {{"uid", "tpl-test-0001"},
                               {"name", "Test"},
                               {"category", "仪表管理"},
                               {"version", "1.0.0"},
                               {"min_aims_version", "1.0.14"}};
    nlohmann::json templ = {{"devices", {{"device_code", "DEV-001"}}}};
    std::string raw = tpl::build_package(manifest, templ, std::string("readme"));
    tpl::ParsedPackage parsed;
    std::string err;
    ASSERT_TRUE(tpl::parse_package(raw, parsed, err)) << err;
    EXPECT_EQ(parsed.manifest["uid"].get<std::string>(), "tpl-test-0001");
    EXPECT_EQ(parsed.templ["devices"]["device_code"].get<std::string>(), "DEV-001");
    EXPECT_EQ(parsed.readme, "readme");
    // Not a zip.
    tpl::ParsedPackage bad;
    EXPECT_FALSE(tpl::parse_package("not a zip", bad, err));
    EXPECT_FALSE(err.empty());
    // Traversal member is refused.
    std::string evil = tbl::build_zip({{"../evil.json", "{}"},
                                       {"manifest.json", manifest.dump()},
                                       {"template.json", templ.dump()}});
    EXPECT_FALSE(tpl::parse_package(evil, bad, err));
}

TEST(TemplateCentre, SeedBuiltinIdempotent) {
    DbFixture fx("tplseed.db");
    auto &db = *fx.db;
    int first = tpl::seed_builtin_templates(db);
    EXPECT_EQ(first, 20);
    int second = tpl::seed_builtin_templates(db);
    EXPECT_EQ(second, 0);
    auto rows = db.query("SELECT COUNT(*) FROM template_registry WHERE source = 'system'", {});
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(sql::cell_int(rows[0], 0).value_or(0), 20);
}

// ---------------- measurement import ----------------

TEST(MeasurementImport, WideLayout) {
    tbl::TableData t;
    t.headers = {"time", "Methane", "Oxygen"};
    t.rows = {{"2024-01-01 00:00:00", "1.5", "20.9"},
              {"2024-01-01 01:00:00", "1.6", "20.8"},
              {"bad-time", "1.7", "20.7"}};
    mimp::Converted conv;
    std::string err;
    ASSERT_TRUE(mimp::dataframe_to_measurements(t, 1, 7, std::nullopt, conv, err)) << err;
    EXPECT_EQ(conv.format, "wide");
    EXPECT_EQ(conv.time_column, "time");
    ASSERT_EQ(conv.rows.size(), 4u);  // 2 times x 2 components; bad time skipped
    EXPECT_EQ(conv.rows[0].component_name, "Methane");
    EXPECT_EQ(conv.rows[0].import_id.value_or(0), 7);
    ASSERT_EQ(conv.warnings.size(), 1u);
    EXPECT_NE(conv.warnings[0].find("unparseable timestamp"), std::string::npos);
}

TEST(MeasurementImport, LongLayout) {
    tbl::TableData t;
    t.headers = {"time", "component", "value"};
    t.rows = {{"2024-01-01 00:00:00", "Methane", "1.5"},
              {"2024-01-01 00:00:00", "Methane", "not-a-number"},
              {"2024-01-01 01:00:00", "Oxygen", "20.9"}};
    mimp::Converted conv;
    std::string err;
    ASSERT_TRUE(mimp::dataframe_to_measurements(t, 1, 7, std::nullopt, conv, err)) << err;
    EXPECT_EQ(conv.format, "long");
    ASSERT_EQ(conv.rows.size(), 2u);
    EXPECT_EQ(conv.rows[0].value, 1.5);
    ASSERT_EQ(conv.warnings.size(), 1u);
    EXPECT_NE(conv.warnings[0].find("non-numeric value"), std::string::npos);
}

TEST(MeasurementImport, NoTimestamps) {
    tbl::TableData t;
    t.headers = {"time", "Methane"};
    t.rows = {{"nonsense", "1.5"}};
    mimp::Converted conv;
    std::string err;
    EXPECT_FALSE(mimp::dataframe_to_measurements(t, 1, 7, std::nullopt, conv, err));
    EXPECT_NE(err.find("Could not parse any timestamps"), std::string::npos);
}

// ---------------- metrics ----------------

TEST(Metrics, NormalizeAndSnapshot) {
    EXPECT_EQ(metrics::normalize_path("/api/v1/devices/123"), "/api/v1/devices/{id}");
    EXPECT_EQ(metrics::normalize_path("/api/v1/devices/abc-def"),
              "/api/v1/devices/abc-def");
    EXPECT_EQ(metrics::normalize_path("/api/v1/users/550e8400-e29b-41d4-a716-446655440000"),
              "/api/v1/users/{uuid}");
    metrics::request_started();
    metrics::observe("GET", "/api/v1/devices/1", 200, 12.5);
    metrics::observe("GET", "/api/v1/devices/2", 500, 250.0);
    auto snap = metrics::snapshot_json();
    EXPECT_TRUE(snap.contains("requests"));
    EXPECT_TRUE(snap.contains("latency_ms"));
    EXPECT_GE(snap["requests"]["total"].get<int64_t>(), 2);
    std::string prom = metrics::prometheus_text();
    EXPECT_NE(prom.find("aims_requests_total"), std::string::npos);
    EXPECT_NE(prom.find("aims_request_duration_ms_bucket"), std::string::npos);
    EXPECT_NE(prom.find("aims_process_resident_memory_bytes"), std::string::npos);
}
