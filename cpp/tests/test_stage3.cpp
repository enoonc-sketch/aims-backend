// Stage 3 tests: download mirrors, model downloader (local HTTP fixture
// with Range resume + SHA-256), llama.cpp engine interface (mock +
// real-library discovery), model registry, RAG pure helpers (tokenizer,
// BoW, FTS expression, RRF, domain rerank), app-layer hybrid search on a
// seeded SQLite KB, model scan, AI generation grounding, analysis reading,
// ROI, lab certification, device selection, system info, model recommend,
// engine installer catalog, py-packages catalog.
//
// Numeric expectations are hand-computed from the Python semantics the
// port mirrors (rag.py / download_mirrors.py / model_recommend.py /
// ai_generate.py / analysis_reading.py / roi_analysis.py /
// lab_analysis.py); no fixture data is invented beyond what the tests
// themselves seed.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#ifdef _WIN32
// Winsock2 provides the socket APIs on Windows; the POSIX headers do
// not exist on MSVC (C1083). Same shim as comm_test.cpp.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dbghelp.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#ifdef _WIN32
// SOCKET is UINT_PTR on Windows (not int) and closes with closesocket.
using socket_t = SOCKET;
#define CLOSE_SOCKET closesocket
#define SOCK_SHUT_RDWR SD_BOTH
#else
using socket_t = int;
#define CLOSE_SOCKET close
#define SOCK_SHUT_RDWR SHUT_RDWR
#endif

// Socket calls require Winsock to be initialised (WSAStartup).
inline void ensure_winsock() {
#ifdef _WIN32
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
#endif
}
#ifdef _WIN32
namespace {
// R14 diagnostic (T3): three tests in this binary SEGFAULT on CI with no
// stack trace (--output-on-failure gives nothing extra — the process
// just dies). R13's theory (EVP_MD_CTX_new() returning null) is ruled
// out: the null checks are already in model_downloader.cpp and throw
// std::runtime_error instead of crashing, but CI #20 still shows raw
// SEGFAULTs, so the crash is elsewhere. This filter is the only way to
// get an address/module/stack out of a crash we cannot yet locate in
// source. Installed via SetUnhandledExceptionFilter at static-init time
// (same technique as the T1 StartupProbe: guaranteed to run before any
// TEST_F body, before gtest_main's main() even). It prints to stderr
// with fprintf+fflush (unbuffered) so the output survives the crash
// that follows immediately after, then returns
// EXCEPTION_CONTINUE_SEARCH so the OS's default handling (process exit
// with the crash code) still happens — ctest must keep seeing the test
// as crashed/failed; this filter only adds a log line, it never
// swallows the fault.
// What this proves: the faulting instruction's address, which module it
// is in (by base-address range) and its offset within that module, the
// exception code (e.g. 0xC0000005 = access violation), and — when
// dbghelp can resolve symbols — a symbolized call stack via
// StackWalk64+SymFromAddr.
// What this does NOT prove: a symbol name if the Release build has no
// PDB for the crashing module (MSVC /Zi/Z7 was not requested for this
// target and hardening flags are not to be touched this round — see the
// R14 task notes; if symbols are missing, the module+offset alone is
// still enough to locate the crash with a disassembler or a manual
// addr2line-equivalent against a matching local build). It also cannot
// prove anything if the crash happens *during* static initialization
// itself, before this filter is installed — static initializer order
// across TUs is unspecified, same caveat as T1b. If stage3 tests start
// crashing before this prints, the next fallback is replacing this
// target's GTest::gtest_main with a custom main() that installs the
// filter as its very first statement (not done here, since none of the
// three known crashes have shown evidence of crashing that early).
LONG WINAPI CrashDiagFilter(EXCEPTION_POINTERS *info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    const void *addr = info->ExceptionRecord->ExceptionAddress;
    std::fprintf(stderr, "[crash-filter] >>> unhandled exception 0x%08lX at %p\n",
                 static_cast<unsigned long>(code), addr);
    std::fflush(stderr);

    HMODULE mod = nullptr;
    char modPath[MAX_PATH] = {0};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCSTR>(addr), &mod) &&
        GetModuleFileNameA(mod, modPath, MAX_PATH)) {
        const auto offset = reinterpret_cast<uintptr_t>(addr) -
                            reinterpret_cast<uintptr_t>(mod);
        std::fprintf(stderr, "[crash-filter] >>> module: %s + 0x%llx\n", modPath,
                     static_cast<unsigned long long>(offset));
        std::fflush(stderr);
    } else {
        std::fprintf(stderr, "[crash-filter] >>> module: <could not resolve>\n");
        std::fflush(stderr);
    }

    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    if (SymInitialize(process, nullptr, TRUE)) {
        CONTEXT *ctx = info->ContextRecord;
        STACKFRAME64 frame{};
#if defined(_M_X64)
        DWORD machine = IMAGE_FILE_MACHINE_AMD64;
        frame.AddrPC.Offset = ctx->Rip;
        frame.AddrFrame.Offset = ctx->Rbp;
        frame.AddrStack.Offset = ctx->Rsp;
#else
        DWORD machine = IMAGE_FILE_MACHINE_I386;
        frame.AddrPC.Offset = ctx->Eip;
        frame.AddrFrame.Offset = ctx->Ebp;
        frame.AddrStack.Offset = ctx->Esp;
#endif
        frame.AddrPC.Mode = AddrModeFlat;
        frame.AddrFrame.Mode = AddrModeFlat;
        frame.AddrStack.Mode = AddrModeFlat;
        std::fprintf(stderr, "[crash-filter] >>> stack:\n");
        std::fflush(stderr);
        for (int i = 0; i < 32; ++i) {
            if (!StackWalk64(machine, process, thread, &frame, ctx, nullptr,
                             SymFunctionTableAccess64, SymGetModuleBase64, nullptr))
                break;
            if (frame.AddrPC.Offset == 0) break;
            char symBuf[sizeof(SYMBOL_INFO) + MAX_SYM_NAME];
            auto *sym = reinterpret_cast<SYMBOL_INFO *>(symBuf);
            sym->SizeOfStruct = sizeof(SYMBOL_INFO);
            sym->MaxNameLen = MAX_SYM_NAME;
            DWORD64 disp = 0;
            if (SymFromAddr(process, frame.AddrPC.Offset, &disp, sym)) {
                std::fprintf(stderr, "[crash-filter]   #%d 0x%llx %s+0x%llx\n", i,
                             static_cast<unsigned long long>(frame.AddrPC.Offset), sym->Name,
                             static_cast<unsigned long long>(disp));
            } else {
                std::fprintf(stderr, "[crash-filter]   #%d 0x%llx <no symbol>\n", i,
                             static_cast<unsigned long long>(frame.AddrPC.Offset));
            }
            std::fflush(stderr);
        }
        SymCleanup(process);
    } else {
        std::fprintf(stderr, "[crash-filter] >>> SymInitialize failed; no symbolized stack\n");
        std::fflush(stderr);
    }
    // Never swallow the crash: let the OS proceed as if this filter did
    // not exist, so ctest still observes a hard failure.
    return EXCEPTION_CONTINUE_SEARCH;
}

struct CrashFilterInstaller {
    CrashFilterInstaller() {
        SetUnhandledExceptionFilter(CrashDiagFilter);
        std::fprintf(stderr, "[crash-filter] >>> installed at static-init\n");
        std::fflush(stderr);
    }
} g_crashFilterInstaller;
}  // namespace
#endif  // _WIN32


#include "ai_cores.h"
#include "ai_generate.h"
#include "analysis_reading.h"
#include "config.h"
#include "db.h"
#include "device_selection.h"
#include "download_mirrors.h"
#include "engine_installer.h"
#include "lab_analysis.h"
#include "llm_engine.h"
#include "migrate.h"
#include "model_downloader.h"
#include "model_recommend.h"
#include "model_registry.h"
#include "py_packages.h"
#include "rag.h"
#include "roi_analysis.h"
#include "seeds.h"
#include "system_info.h"

using namespace aims;

namespace {

std::string tmp_dir() {
    std::string base = (std::filesystem::temp_directory_path() / "aims_stage3_tests").string();
    std::filesystem::create_directories(base);
    return base;
}

std::string tmp_db_path(const std::string &name) {
    std::string p = tmp_dir() + "/" + name;
    std::error_code ec;
    std::filesystem::remove(p, ec);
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
        std::filesystem::remove(path, ec);
    }
};

void expect_near(double got, double want, double tol) {
    EXPECT_NEAR(got, want, tol) << "got " << got << " want " << want;
}

// ---------------- download mirrors ----------------

TEST(Mirrors, NormalizeMode) {
    EXPECT_EQ(dl::normalize_mode(std::nullopt), "mirror_first");
    EXPECT_EQ(dl::normalize_mode(std::string("auto")), "auto");
    EXPECT_EQ(dl::normalize_mode(std::string("bogus")), "mirror_first");
}

TEST(Mirrors, Candidates) {
    dl::MirrorConfig cfg;  // defaults: mirror_first, hf-mirror, ghproxy
    auto cands = dl::candidates(
        "https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/model.gguf", {}, cfg);
    ASSERT_GE(cands.size(), 2u);
    EXPECT_EQ(cands[0].url,
              "https://hf-mirror.com/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/model.gguf");
    EXPECT_EQ(cands[0].kind, "mirror");
    auto gh = dl::candidates("https://github.com/ggml-org/llama.cpp/releases/download/b1/x.zip", {},
                             cfg);
    bool has_proxy = false;
    for (const auto &c : gh)
        if (c.url.rfind("https://ghproxy.cn/https://github.com/", 0) == 0) has_proxy = true;
    EXPECT_TRUE(has_proxy);
    auto plain = dl::candidates("https://example.com/file.bin", {}, cfg);
    ASSERT_EQ(plain.size(), 1u);
    EXPECT_EQ(plain[0].kind, "primary");
}

TEST(Mirrors, Describe) {
    dl::MirrorConfig cfg;
    auto d = dl::describe(cfg);
    EXPECT_EQ(d["mode"].get<std::string>(), "mirror_first");
    EXPECT_TRUE(d.contains("modes"));
    EXPECT_TRUE(d.contains("rules"));
}

// ---------------- model downloader: SHA + local HTTP fixture ---------

// Minimal single-threaded HTTP server with Range support. Serves `payload`
// at /file.bin; honors Range (206) and returns 416 when the range starts
// past the end.
class RangeServer {
public:
    explicit RangeServer(std::string payload) : payload_(std::move(payload)) {
        ensure_winsock();
        sock_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        bind(sock_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
        listen(sock_, 8);
        sockaddr_in bound{};
        socklen_t len = sizeof(bound);
        getsockname(sock_, reinterpret_cast<sockaddr *>(&bound), &len);
        port_ = ntohs(bound.sin_port);
        thread_ = std::thread([this] { serve(); });
    }
    ~RangeServer() {
        stop_ = true;
        shutdown(sock_, SOCK_SHUT_RDWR);
        CLOSE_SOCKET(sock_);
        if (thread_.joinable()) thread_.join();
    }
    int port() const { return port_; }
    std::string url() const {
        return "http://127.0.0.1:" + std::to_string(port_) + "/file.bin";
    }

private:
    void serve() {
        while (!stop_) {
            socket_t fd = accept(sock_, nullptr, nullptr);
            if (fd == static_cast<socket_t>(-1)) break;
            std::string req;
            char buf[4096];
            auto n = recv(fd, buf, sizeof(buf) - 1, 0);
            if (n > 0) {
                buf[n] = '\0';
                req = buf;
            }
            std::string body = payload_;
            int status = 200;
            std::string extra_headers;
            auto range_pos = req.find("Range: bytes=");
            if (range_pos != std::string::npos) {
                size_t start = std::stoul(req.substr(range_pos + 13));
                if (start >= payload_.size()) {
                    status = 416;
                    body.clear();
                    extra_headers = "Content-Range: bytes */" +
                                    std::to_string(payload_.size()) + "\r\n";
                } else {
                    status = 206;
                    body = payload_.substr(start);
                    extra_headers = "Content-Range: bytes " + std::to_string(start) + "-" +
                                    std::to_string(payload_.size() - 1) + "/" +
                                    std::to_string(payload_.size()) + "\r\n";
                }
            }
            std::string resp = "HTTP/1.1 " + std::to_string(status) +
                               (status == 200   ? " OK\r\n"
                                : status == 206 ? " Partial Content\r\n"
                                                : " Range Not Satisfiable\r\n") +
                               "Content-Length: " + std::to_string(body.size()) + "\r\n" +
                               extra_headers + "Connection: close\r\n\r\n" + body;
            send(fd, resp.data(), resp.size(), 0);
            CLOSE_SOCKET(fd);
        }
    }
    std::string payload_;
    socket_t sock_ = static_cast<socket_t>(-1);
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

TEST(Downloader, Sha256KnownVectors) {
    EXPECT_EQ(dl::sha256_bytes(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(dl::sha256_bytes("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string path = tmp_db_path("sha_test.bin");
    {
        std::ofstream out(path, std::ios::binary);
        out << "abc";
    }
    auto h = dl::sha256_file(path);
    ASSERT_TRUE(h.has_value());
    EXPECT_EQ(*h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::filesystem::remove(path);
}

TEST(Downloader, ResumeAndHash) {
    std::string payload;
    for (int i = 0; i < 200; ++i) payload += "0123456789ABCDEF";
    RangeServer server(payload);
    std::string dest = tmp_db_path("dl_test.bin");
    dl::MirrorConfig cfg;
    cfg.mode = "primary_only";
    // Full download.
    auto res = dl::download_binary(server.url(), {}, dest, cfg);
    EXPECT_EQ(res.size_bytes, static_cast<int64_t>(payload.size()));
    EXPECT_EQ(res.sha256, dl::sha256_bytes(payload));
    EXPECT_EQ(res.used_url, server.url());
    // Resume: truncate the .part handling by deleting the file and
    // pre-seeding a .part with the first half, then re-downloading.
    std::filesystem::remove(dest);
    std::string part = dest + ".part";
    {
        std::ofstream out(part, std::ios::binary);
        out << payload.substr(0, payload.size() / 2);
    }
    auto res2 = dl::download_binary(server.url(), {}, dest, cfg);
    EXPECT_EQ(res2.size_bytes, static_cast<int64_t>(payload.size()));
    EXPECT_EQ(res2.sha256, dl::sha256_bytes(payload));
    {
        // R16 fix (CI #28): the reader must be closed before remove()
        // below. Windows refuses to delete a file that is still open
        // (ERROR_SHARING_VIOLATION: "being used by another process");
        // Linux unlinks open files happily, which is why this only
        // failed on the Windows runner. Scoping the ifstream closes the
        // handle at the end of the block.
        std::ifstream in(dest, std::ios::binary);
        std::string got((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(got, payload);
    }
    std::filesystem::remove(dest);
    std::filesystem::remove(part);
    // Wrong expected hash is a failure.
    std::string dest2 = tmp_db_path("dl_test2.bin");
    EXPECT_THROW(dl::download_binary(server.url(), {}, dest2, cfg,
                                     std::string("000000000000000000000000000000000000000000000000"
                                                 "0000000000000000")),
                 std::runtime_error);
    std::filesystem::remove(dest2);
    std::filesystem::remove(dest2 + ".part");
}

// ---------------- model registry ----------------

TEST(ModelRegistry, RoundTrip) {
    std::string dir = tmp_dir() + "/models_reg";
    std::filesystem::create_directories(dir);
    EXPECT_EQ(registry::get_active(dir, "llm"), "llm-qwen2.5-0.5b-instruct-q4");
    EXPECT_EQ(registry::get_active(dir, "embedding"), "embedding-bge-small-zh");
    registry::set_active(dir, "llm", "llm-test-model");
    EXPECT_EQ(registry::get_active(dir, "llm"), "llm-test-model");
    EXPECT_EQ(registry::get_active(dir, "embedding"), "embedding-bge-small-zh");
    std::filesystem::remove_all(dir);
}

// ---------------- RAG pure helpers ----------------

TEST(Rag, TokenizeAsciiCjkOneClass) {
    auto toks = rag::tokenize("Methane reading 2000甲烷");
    ASSERT_EQ(toks.size(), 3u);
    EXPECT_EQ(toks[0], "methane");
    EXPECT_EQ(toks[1], "reading");
    EXPECT_EQ(toks[2], "2000甲烷");
    EXPECT_TRUE(rag::tokenize("a").empty());  // single chars dropped
    EXPECT_EQ(rag::tokenize("H2S")[0], "h2s");
}

TEST(Rag, BowCosine) {
    auto a = rag::bow("methane high methane");
    auto b = rag::bow("methane high methane");
    expect_near(rag::bow_cosine(a, b), 1.0, 1e-12);
    expect_near(rag::bow_cosine(a, rag::bow("hydrogen low")), 0.0, 1e-12);
    expect_near(rag::vec_cosine({1, 0, 0}, {0, 1, 0}), 0.0, 1e-12);
    expect_near(rag::vec_cosine({1, 2}, {2, 4}), 1.0, 1e-12);
}

TEST(Rag, FtsMatchExpr) {
    auto e = rag::fts_match_expr("abc");
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(*e, "\"abc\"");
    auto e2 = rag::fts_match_expr("GC-2000 column");
    ASSERT_TRUE(e2.has_value());
    EXPECT_NE(e2->find("\"column\""), std::string::npos);
    EXPECT_NE(e2->find("\"2000\""), std::string::npos);
    EXPECT_FALSE(rag::fts_match_expr("a").has_value());
}

TEST(Rag, Rrf) {
    expect_near(rag::rrf(1, 1.2), 1.2 / 61.0, 1e-12);
    EXPECT_EQ(rag::rrf(std::nullopt, 1.0), 0.0);
    expect_near(rag::rrf(0, 1.0), 1.0 / 60.0, 1e-12);
}

TEST(Rag, DomainRerankExactMultipliers) {
    rag::Hit h;
    h.rrf_score = 0.02;
    h.chunk.device_model = "GC-2000";
    h.chunk.component = "sample line";
    h.chunk.alarm_code = "FID_FLAME_OUT";
    h.chunk.solution = "Check the sample line for leaks.";
    auto out = rag::domain_rerank({h}, std::string("GC-2000"), std::string("sample line"),
                                  std::string("FID_FLAME_OUT"));
    ASSERT_EQ(out.size(), 1u);
    // 0.02*100 * 1.35 (model) * 1.40 (alarm) * 1.20 (component) * 1.15 (solution)
    expect_near(out[0].rerank_score, 5.2164, 1e-9);
    EXPECT_EQ(out[0].rerank_reasons.size(), 4u);
    // Model mismatch penalises x0.65 instead.
    auto out2 = rag::domain_rerank({h}, std::string("GC-3000"), std::nullopt, std::nullopt);
    expect_near(out2[0].rerank_score, 0.02 * 100 * 0.65 * 1.15, 1e-9);
}

TEST(Rag, PgRrfSqlShape) {
    std::string sql = rag::pg_rrf_sql();
    EXPECT_NE(sql.find("embedding <=> CAST(? AS vector)"), std::string::npos);
    EXPECT_NE(sql.find("similarity"), std::string::npos);
    EXPECT_NE(sql.find("rrf"), std::string::npos);
}

// ---------------- RAG hybrid search on a seeded KB ----------------

void seed_rag_kb(db::Db &db) {
    db.exec_params("INSERT INTO knowledge_documents (title, doc_type, status) VALUES (?, ?, ?)",
                   {"GC-2000 Manual", "manual", "ready"});
    db.exec_params("INSERT INTO knowledge_documents (title, doc_type, status) VALUES (?, ?, ?)",
                   {"FID Troubleshooting", "manual", "ready"});
    db.exec_params("INSERT INTO knowledge_documents (title, doc_type, status) VALUES (?, ?, ?)",
                   {"Column Replacement SOP", "sop", "ready"});
    auto ins = [&](int doc, int idx, const std::string &content,
                   const std::string &model, const std::string &comp,
                   const std::string &alarm) {
        db.exec_params(
            "INSERT INTO knowledge_chunks (document_id, chunk_index, content, device_model, "
            "component, alarm_code, solution) VALUES (?, ?, ?, ?, ?, ?, ?)",
            {std::to_string(doc), std::to_string(idx), content, model, comp, alarm,
             "Check and fix."});
    };
    ins(1, 0,
        "Methane reading is high on the GC-2000. Check the sample line for leaks and verify "
        "calibration gas purity.",
        "GC-2000", "sample line", "");
    ins(2, 0,
        "Detector flame out alarm FID_FLAME_OUT on the Flame Ionization Detector. Check "
        "hydrogen and air supply pressures for the detector.",
        "GC-2000", "FID", "FID_FLAME_OUT");
    ins(3, 0,
        "GC-2000 column replacement procedure: isolate carrier gas before maintenance, replace "
        "the column and leak check the fittings.",
        "GC-2000", "column", "");
}

TEST(Rag, HybridSearchFindsExpectedChunks) {
    DbFixture fx("stage3_rag.db");
    seed_rag_kb(*fx.db);
    auto [hits, trace] = rag::search_hybrid(*fx.db, "Methane reading is high, what should I check?", 5);
    ASSERT_FALSE(hits.empty());
    EXPECT_EQ(std::get<0>(hits[0]).id, 1);
    EXPECT_TRUE(trace.rfind("rag_", 0) == 0);
    auto [hits2, trace2] = rag::search_hybrid(*fx.db, "detector flame out alarm", 5);
    ASSERT_FALSE(hits2.empty());
    EXPECT_EQ(std::get<0>(hits2[0]).id, 2);
    auto [hits3, trace3] = rag::search_hybrid(*fx.db, "how to replace the column and leak check", 5);
    ASSERT_FALSE(hits3.empty());
    EXPECT_EQ(std::get<0>(hits3[0]).id, 3);
    // Trace was persisted.
    auto row = fx.db->query_one("SELECT COUNT(*) FROM rag_retrieval_traces WHERE trace_id = ?",
                                {trace});
    ASSERT_TRUE(row.has_value());
    EXPECT_GT(std::stoll(*(*row)[0]), 0);
}

TEST(Rag, AnswerEmptyKb) {
    DbFixture fx("stage3_rag_empty.db");
    auto [answer, sources] = rag::rag_answer(*fx.db, fx.settings, "anything at all?");
    EXPECT_TRUE(answer.rfind("No relevant knowledge found", 0) == 0);
    EXPECT_TRUE(sources.empty());
}

// ---------------- model scan ----------------

TEST(AiCores, ScanLocalRegistersGguf) {
    DbFixture fx("stage3_scan.db");
    std::string dir = tmp_dir() + "/models_scan";
    std::filesystem::create_directories(dir);
    std::string gguf = dir + "/tiny-test.gguf";
    {
        std::ofstream out(gguf, std::ios::binary);
        out << "GGUF";
        out << std::string(64, '\0');
    }
    // A non-GGUF file must be skipped.
    {
        std::ofstream out(dir + "/not-a-model.gguf", std::ios::binary);
        out << "NOPE" << std::string(64, '\0');
    }
    auto res = ai_cores::scan_local_models(*fx.db, dir);
    ASSERT_TRUE(res.contains("registered"));
    ASSERT_EQ(res["registered"].size(), 1u);
    EXPECT_EQ(res["registered"][0]["id"].get<std::string>(), "local-tiny-test");
    auto row = fx.db->query_one(
        "SELECT sha256, source_url FROM ai_core_packs WHERE core_id = 'local-tiny-test'");
    ASSERT_TRUE(row.has_value());
    EXPECT_EQ((*row)[1].value_or(""), "local-import");
    EXPECT_EQ((*row)[0].value_or("").size(), 64u);  // hex SHA-256
    std::filesystem::remove_all(dir);
}

// ---------------- LLM engine ----------------

TEST(LlmEngine, TruncateAtChatStop) {
    // No marker: unchanged. Marker (as literal text, which greedy decoding
    // on a small model can emit instead of the real EOG token): cut there.
    EXPECT_EQ(llm::truncate_at_chat_stop("plain answer"), "plain answer");
    EXPECT_EQ(llm::truncate_at_chat_stop("good part<|im_end|>Human: fake turn"),
              "good part");
    EXPECT_EQ(llm::truncate_at_chat_stop("a<|im_start|>user\nb"), "a");
    EXPECT_EQ(llm::truncate_at_chat_stop("x<|endoftext|>y"), "x");
    EXPECT_EQ(llm::truncate_at_chat_stop("<|im_end|>nothing"), "");
    // Earliest marker wins.
    EXPECT_EQ(llm::truncate_at_chat_stop("a<|im_start|>b<|im_end|>c"), "a");
}

// Stage-3 decode fix (2026-11-25): temperature sampling + repetition
// penalty + sentence-level repetition guard replace greedy argmax.
TEST(LlmEngine, SampleNextTokenArgmaxAtZeroTemp) {
    float logits[] = {1.0f, 5.0f, 2.0f};
    uint64_t rng = 12345;
    EXPECT_EQ(llm::sample_next_token(logits, 3, {}, 0.0, 1.0, rng), 1);
}

TEST(LlmEngine, SampleNextTokenRepetitionPenalty) {
    // Token 0 leads (10 vs 9.5), but it is in `recent`: penalty 2.0
    // halves it to 5, so argmax (temperature 0) picks token 1.
    float logits[] = {10.0f, 9.5f};
    uint64_t rng = 12345;
    EXPECT_EQ(llm::sample_next_token(logits, 2, {0}, 0.0, 2.0, rng), 1);
    // Without the penalty the leader still wins.
    float logits2[] = {10.0f, 9.5f};
    EXPECT_EQ(llm::sample_next_token(logits2, 2, {}, 0.0, 2.0, rng), 0);
}

TEST(LlmEngine, SampleNextTokenDeterministic) {
    // Same logits + same seed -> same token (stable comparisons).
    float a[] = {1.0f, 2.0f, 3.0f, 0.5f};
    float b[] = {1.0f, 2.0f, 3.0f, 0.5f};
    uint64_t rng1 = 999;
    uint64_t rng2 = 999;
    EXPECT_EQ(llm::sample_next_token(a, 4, {}, 0.3, 1.1, rng1),
              llm::sample_next_token(b, 4, {}, 0.3, 1.1, rng2));
}

TEST(LlmEngine, RepeatedSentenceGuard) {
    // The stage-7 loop shape: two sentences alternating to max tokens.
    const std::string loop =
        "The device is an O2 analyzer. The device is connected to a sensor. "
        "The device is an O2 analyzer. The device is connected to a sensor. "
        "The device is an O2 analyzer.";
    EXPECT_TRUE(llm::has_repeated_sentence(loop));
    EXPECT_EQ(llm::truncate_at_repetition(loop),
              "The device is an O2 analyzer. The device is connected to a sensor.");
    // Clean text: unchanged. Two repeats are not a loop yet.
    const std::string clean =
        "The device is an O2 analyzer. Check the calibration. The device is an O2 analyzer.";
    EXPECT_FALSE(llm::has_repeated_sentence(clean));
    EXPECT_EQ(llm::truncate_at_repetition(clean), clean);
    EXPECT_FALSE(llm::has_repeated_sentence("Single sentence only."));
}

TEST(LlmEngine, MockChatAndEmbed) {
    auto engine = llm::make_mock_engine(8);
    auto chat = engine->chat("hello", std::nullopt);
    ASSERT_TRUE(chat.has_value());
    EXPECT_FALSE(chat->empty());
    auto vecs = engine->embed({"hello world", "hello world"});
    ASSERT_TRUE(vecs.has_value());
    ASSERT_EQ(vecs->size(), 2u);
    // Deterministic: identical texts give identical vectors; L2-normalised.
    EXPECT_EQ((*vecs)[0], (*vecs)[1]);
    double norm = 0;
    for (float v : (*vecs)[0]) norm += v * v;
    expect_near(std::sqrt(norm), 1.0, 1e-6);
}

TEST(LlmEngine, BackendDiscovery) {
    // The sandbox venv ships the pinned llama-cpp-python wheel; discovery
    // must find it (or honestly report absence on a machine without it).
    bool available = llm::llama_backend_available();
    if (available) {
        EXPECT_FALSE(llm::llama_library_path().empty());
        EXPECT_EQ(std::string(llm::kLlamaCppPythonVersion), "0.2.90");
    } else {
        EXPECT_TRUE(llm::llama_library_path().empty());
    }
}

// End-to-end check against the real downloaded models (skipped when they
// are absent). This is the test that would have caught the two llama.cpp
// call-site bugs found during the stage-3 comparison: (a) get_logits_ith
// indexes tokens within the batch, so chat must ask for the LAST prompt
// token (passing 0 returned NULL and silently disabled all local chat);
// (b) the embedding context must leave pooling_type UNSPECIFIED so
// llama.cpp infers the model's own pooling (CLS for bge-small-zh-v1.5) —
// forcing MEAN produced vectors at cosine 0.90 against Python's.
TEST(LlmEngine, RealModelsEmbedAndChat) {
    const char *home = std::getenv("HOME");
    if (!home) GTEST_SKIP() << "no HOME";
    std::string emb_path =
        std::string(home) + "/workspace/stage3_models/embedding/bge-small-zh-v1.5-f16.gguf";
    std::string llm_path =
        std::string(home) + "/workspace/stage3_models/llm/qwen2.5-0.5b-instruct-q4_k_m.gguf";
    if (!std::filesystem::is_regular_file(emb_path) ||
        !std::filesystem::is_regular_file(llm_path)) {
        GTEST_SKIP() << "stage3 models not present";
    }
    Settings s = test_settings();
    std::string error;
    auto emb = llm::make_llama_engine(emb_path, true, s, error);
    ASSERT_TRUE(emb) << error;
    auto vecs = emb->embed({"Methane reading is high on the GC-2000. Do a sample line "
                            "leak check and verify calibration gas purity before replacing "
                            "parts."});
    ASSERT_TRUE(vecs.has_value());
    ASSERT_EQ(vecs->size(), 1u);
    ASSERT_EQ((*vecs)[0].size(), 512u);
    // Reference first components from llama-cpp-python (CLS pooling) for
    // this exact text; same library + same model must agree closely.
    const std::vector<double> ref = {-0.176045, 0.028806, 0.036898, -0.4373, -0.092732};
    for (size_t i = 0; i < ref.size(); ++i)
        EXPECT_NEAR((*vecs)[0][i], ref[i], 1e-4) << "dim " << i;
    auto chat_engine = llm::make_llama_engine(llm_path, false, s, error);
    ASSERT_TRUE(chat_engine) << error;
    auto answer = chat_engine->chat("Say hello in one short sentence.", std::nullopt);
    ASSERT_TRUE(answer.has_value()) << "local chat returned nothing";
    EXPECT_FALSE(answer->empty());
}

// ---------------- AI generation grounding ----------------

TEST(AiGenerate, UngroundedNumbers) {
    std::string facts = "The pressure is 200 kPa and the temperature is 25 ℃.";
    EXPECT_TRUE(ai_gen::ungrounded_numbers("Pressure is 200 kPa.", facts).empty());
    auto bad = ai_gen::ungrounded_numbers("Pressure is 350 kPa.", facts);
    ASSERT_EQ(bad.size(), 1u);
    EXPECT_NE(bad[0].find("350"), std::string::npos);
    // Plain small integers (<= 20) without a unit are ignored.
    EXPECT_TRUE(ai_gen::ungrounded_numbers("Check the 3 valves.", facts).empty());
    // A small integer WITH a unit must match the unit class.
    EXPECT_FALSE(ai_gen::ungrounded_numbers("Wait 5 min.", facts).empty());
    EXPECT_EQ(ai_gen::normalize_sop_type("calibration").value_or(""), "Calibration");
    EXPECT_FALSE(ai_gen::normalize_sop_type("bogus").has_value());
    EXPECT_EQ(ai_gen::status_text("certified", "zh"), "通过（认证）");
}

TEST(AiGenerate, SopTemplateHasDraftBanner) {
    nlohmann::json ctx;
    ctx["device"] = {{"code", "DEV-1"}, {"name", "GC-2000"}};
    ctx["sop_type"] = "Calibration";
    ctx["component"] = "FID";
    auto [title, md] = ai_gen::sop_template(ctx, "zh");
    EXPECT_FALSE(title.empty());
    EXPECT_NE(md.find("草稿"), std::string::npos);
}

// ---------------- analysis reading / ROI / lab ----------------

TEST(AnalysisReading, FlatSeriesFindings) {
    nlohmann::json series;
    series["O2"] = nlohmann::json::array(
        {21.0, 21.0, 21.0, 21.0, 21.0, 21.0, 21.0, 21.0, 21.0, 21.0});
    auto res = reading::read_series(series);
    ASSERT_TRUE(res.contains("findings"));
    ASSERT_TRUE(res.contains("series"));
    EXPECT_EQ(res["series"].size(), 1u);
    bool has_flatline = false;
    for (const auto &f : res["findings"])
        if (f.value("code", std::string("")) == "flatline") has_flatline = true;
    EXPECT_TRUE(has_flatline);
}

TEST(RoiAnalysis, BasicComputation) {
    nlohmann::json asset = {{"purchase_value", 100000.0},
                            {"depreciation_years", 10},
                            {"purchase_date", "2020-01-01"}};
    nlohmann::json records = nlohmann::json::array(
        {{{"cost", 1000.0}, {"performed_at", "2026-06-01"}}});
    auto res = roi::compute_roi(asset, records, nlohmann::json::array(), 0, 12, 50000.0);
    ASSERT_TRUE(res.contains("metrics"));
    EXPECT_GT(res["metrics"]["maintenance_cost"].get<double>(), 0.0);
    EXPECT_TRUE(res.contains("flags"));
}

TEST(LabAnalysis, CertifyPerfectStats) {
    nlohmann::json stats = {{"pairs", 10},
                            {"match_rate", 1.0},
                            {"r_squared", 0.99},
                            {"mape_pct", 1.0},
                            {"bias_pct", 0.5},
                            {"bias_significant", false},
                            {"drift_significant", false}};
    auto cert = lab::certify(stats, 10);
    EXPECT_EQ(cert["status"].get<std::string>(), "certified");
    EXPECT_GE(cert["score"].get<double>(), 99.0);
    EXPECT_TRUE(cert.contains("disclaimer"));
}

// ---------------- device selection ----------------

TEST(DeviceSelection, ParseQueryDetectsComponent) {
    auto parsed = devsel::parse_query(std::string("在线 GC H2S"));
    ASSERT_TRUE(parsed.contains("components"));
    EXPECT_FALSE(parsed["components"].empty());
    auto hit = devsel::search_score(
        {{"device_code", "GC-2000"},
         {"name", "GC-2000"},
         {"status", "online"},
         {"analyzer_type", "GC"},
         {"components", nlohmann::json::array({"H2S"})}},
        parsed);
    ASSERT_TRUE(hit.has_value());
    EXPECT_GT(hit->first, 0.0);
}

// ---------------- system info / recommend / engines / packages --------

TEST(SystemInfo, ReadsRealMachine) {
    auto info = sysinfo::get_system_info();
 // R13 fix (T4/SystemInfo): this assertion hardcoded "Linux", but the
 // Windows CI runner correctly reports "Windows" from
 // sysinfo::get_system_info() (see cpp/backend/src/system_info.cpp) —
 // the test's expectation was platform-wrong, not the product. Assert
 // against whatever platform this binary was actually built for
 // instead of a single hardcoded value, so the test is correct on
 // every CI runner, not just Linux ones.
#if defined(_WIN32)
 EXPECT_EQ(info["platform"].get<std::string>(), "Windows");
#elif defined(__APPLE__)
 EXPECT_EQ(info["platform"].get<std::string>(), "Darwin");
#else
    EXPECT_EQ(info["platform"].get<std::string>(), "Linux");
#endif
    EXPECT_GT(info["cpu_cores"].get<int>(), 0);
    EXPECT_GT(info["total_ram_gb"].get<double>(), 0.0);
    EXPECT_TRUE(info["ram_detected"].get<bool>());
}

TEST(ModelRecommend, ResponseShape) {
    DbFixture fx("stage3_recommend.db");
    auto res = recommend::recommend_models(*fx.db, fx.settings.models_dir);
    ASSERT_TRUE(res.contains("system"));
    ASSERT_TRUE(res.contains("llm_recommendations"));
    ASSERT_TRUE(res.contains("embedding_recommendations"));
 // R13 fix (T4/ModelRecommend): fallback_manifest() (used whenever
 // cores/manifest.json is absent, as on this CI runner — see the
 // "cores/manifest.json not found" warning in the log) intentionally
 // ships only front-end JS assets and local AI rule packs, zero
 // kind=="llm"/"embedding" entries (cpp/backend/src/ai_cores.cpp). So
 // llm_recommendations is correctly empty here, in every environment
 // without a real manifest — this is not a missing-model edge case to
 // special-case, it is what the fallback manifest always produces.
 // Assert the no-model shape instead of asserting a non-empty list:
 // recommended_llm_id must be explicit null, not a fabricated pick.
 EXPECT_TRUE(res["llm_recommendations"].empty());
 EXPECT_TRUE(res["recommended_llm_id"].is_null());
    EXPECT_TRUE(res.contains("recommended_llm_id"));
    EXPECT_TRUE(res.contains("small_llm_ids"));
}

TEST(EngineInstaller, CatalogUninstalled) {
    std::string dir = tmp_dir() + "/models_eng";
    std::filesystem::create_directories(dir);
    auto engines = engine::list_engines(dir);
    ASSERT_EQ(engines.size(), 3u);
    for (const auto &e : engines) EXPECT_FALSE(e["installed"].get<bool>());
    EXPECT_THROW(engine::install_engine("no-such-engine", dir), engine::EngineInstallError);
    EXPECT_THROW(engine::uninstall_engine("no-such-engine", dir), engine::EngineInstallError);
    auto un = engine::uninstall_engine("llama-cpu", dir);
    EXPECT_TRUE(un["uninstalled"].get<bool>());
    EXPECT_FALSE(un["dir_removed"].get<bool>());
    std::filesystem::remove_all(dir);
}

TEST(PyPackages, FrozenCatalog) {
    auto pkgs = pypkg::list_packages(false);
    ASSERT_EQ(pkgs.size(), 6u);
    for (const auto &p : pkgs) {
        EXPECT_FALSE(p["installable"].get<bool>());
        EXPECT_FALSE(p["bundled"].get<bool>());
    }
    EXPECT_THROW(pypkg::install_package("numpy"), std::runtime_error);
    EXPECT_THROW(pypkg::install_package("no-such-package"), std::runtime_error);
}

}  // namespace
