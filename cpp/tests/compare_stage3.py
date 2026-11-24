#!/usr/bin/env python3
"""Stage 3 comparison test: same request sequence against the Python backend
and the C++ backend; compares HTTP status + JSON after normalizing volatile
fields (tokens, timestamps, RAG trace ids).

Coverage: AI cores / model registry / download mirrors / engine info /
packages / native engines, knowledge CRUD + import + template, RAG hybrid
search against the 9 real cases in tests/fixtures/rag_benchmark_100.json
(seeded via the API so both servers embed the same 3 chunks with the same
bge-small-zh model), AI chat (structural only — Python samples at
temperature 0.3, C++ decodes greedy argmax, so wording differs by design),
AI Studio (SOP / ROI / analysis reading / knowledge ask / lab compare /
certify), diagnosis feedback flow, device search/select/facets/context.

Floats are compared with a tolerance, not exact equality. Scores are
rounded to 4dp on both sides; the RAG score tolerance is 1.5e-4 to allow
a last-digit rounding difference from float32/float64 vector paths.

Both servers must be running on FRESH databases (seeded admin/admin only),
with MODELS_DIR pointing at a directory that holds the manifest models
llm/qwen2.5-0.5b-instruct-q4_k_m.gguf and
embedding/bge-small-zh-v1.5-f16.gguf (the same files both servers embed
with). The viewer user is created beforehand by setup_viewer.py (same SQL
on both DBs). Lab samples are seeded by identical SQL on both DBs
(--py-db / --cpp-db).

Usage:
    python3 compare_stage3.py --py http://127.0.0.1:8001 \
        --cpp http://127.0.0.1:18082 \
        --py-db /tmp/conf_py/aims.db --cpp-db /tmp/cpp_stage1_test/aims.db

Known, documented divergences (asserted, not failures):
  * POST /ai/diagnosis/train: see compare_stage2.py (501 convention).
  * GET /ai/packages: the Python dev server is not a frozen EXE, so it
    reports installable=true and the installed llama-cpp version
    ("0.2.90"); the C++ backend models the frozen EXE and reports
    installable=false, version=null, bundled=true for the llama entries.
  * POST /ai/chat (and any LLM narration): wording differs — Python
    temperature 0.3 sampling vs C++ greedy argmax. Only the response
    shape is compared (session_id, non-empty answer == reply, sources).
  * POST /ai/packages/{id}/install for a real package is not compared:
    the Python dev server would really run pip; the C++ backend always
    returns the frozen-EXE 400. Only the unknown-package 400 is compared.
  * POST /ai/engines/{id}/install is not compared (it downloads a real
    ~25-710 MB llama.cpp release); only the unknown-engine 400 and the
    missing-confirm 400 are compared.
"""
import argparse
import io
import json
import math
import os
import re
import sqlite3
import sys
import urllib.request
import urllib.error
import zipfile
from datetime import datetime, timedelta, timezone

ISO_RE = re.compile(
    r"^\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}:?\d{2})?$"
)
TRACE_RE = re.compile(r"^rag_[0-9a-f]{16}$")

FLOAT_TOL = 2e-6
RAG_SCORE_TOL = 1.5e-4
MAX_DIFF = {"value": 0.0, "where": ""}

FIXTURE_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            "..", "..", "tests", "fixtures",
                            "rag_benchmark_100.json")

# Chunk texts seeded via the API. Each chunk contains the fixture's
# expected_content_contains phrases for its 3 cases, verbatim.
CHUNKS = [
    {
        "doc_title": "GC-2000 Manual",
        "content": "Methane reading is high on the GC-2000. Do a sample line leak check "
                   "and verify calibration gas purity before replacing parts.",
        "device_model": "GC-2000",
        "component": "sample line",
        "solution": "Check the sample line for leaks and verify calibration gas purity.",
    },
    {
        "doc_title": "Column Replacement SOP",
        "content": "GC-2000 column replacement procedure: to replace column, isolate "
                   "carrier gas before maintenance, then replace the column and leak "
                   "check the fittings.",
        "device_model": "GC-2000",
        "component": "column",
        "solution": "Isolate carrier gas, replace the column, leak check.",
    },
    {
        "doc_title": "FID Troubleshooting",
        "content": "Detector flame out alarm FID_FLAME_OUT on the Flame Ionization "
                   "Detector. Check hydrogen and air supply pressures for the detector.",
        "device_model": "GC-2000",
        "component": "FID",
        "alarm_code": "FID_FLAME_OUT",
        "solution": "Restore hydrogen and air supply, relight the detector flame.",
    },
]


def normalize(obj, path=""):
    """Replace volatile values with placeholders, recursively."""
    if isinstance(obj, dict):
        out = {}
        for k, v in obj.items():
            if k in ("access_token", "refresh_token"):
                out[k] = "<TOKEN>"
            elif k in ("expires_in", "refresh_expires_in"):
                out[k] = "<TTL>"
            elif k == "jti":
                out[k] = "<JTI>"
            elif k == "latency_ms":
                out[k] = "<MS>"
            elif k == "trace_id" and isinstance(v, str) and TRACE_RE.match(v):
                out[k] = "<TRACE>"
            elif k == "path" and path.endswith(".engine"):
                out[k] = "<PATH>"
            else:
                out[k] = normalize(v, path + "." + k)
        return out
    if isinstance(obj, list):
        return [normalize(v, path) for v in obj]
    if isinstance(obj, str) and ISO_RE.match(obj):
        return "<TIME>"
    if isinstance(obj, str) and "ms" in obj and re.search(r"\d+(\.\d+)?\s*ms", obj):
        return re.sub(r"\d+(\.\d+)?\s*ms", "<MS> ms", obj)
    return obj


def json_equal(a, b, path=""):
    """Structural equality with float tolerance; records the max diff."""
    if isinstance(a, bool) or isinstance(b, bool):
        return a is b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        d = abs(float(a) - float(b))
        if d > MAX_DIFF["value"]:
            MAX_DIFF["value"] = d
            MAX_DIFF["where"] = path
        if "score" in path:
            return d <= RAG_SCORE_TOL
        return d <= FLOAT_TOL
    if isinstance(a, dict) and isinstance(b, dict):
        if set(a) != set(b):
            return False
        return all(json_equal(a[k], b[k], path + "." + k) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(
            json_equal(x, y, f"{path}[{i}]") for i, (x, y) in enumerate(zip(a, b)))
    return a == b


def call(base, method, path, body=None, token=None, params=None, raw=False):
    url = base + path
    if params:
        from urllib.parse import urlencode
        url += "?" + urlencode(params)
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method=method)
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        with urllib.request.urlopen(req, timeout=300) as resp:
            raw_body = resp.read()
            if raw:
                # Return the HTTPMessage itself: .get() is case-insensitive.
                # dict(resp.headers) would break "Content-Type" lookups
                # because uvicorn sends lowercase header names.
                return resp.status, raw_body, resp.headers
            txt = raw_body.decode()
            return resp.status, json.loads(txt) if txt else None
    except urllib.error.HTTPError as e:
        raw_body = e.read()
        if raw:
            return e.code, raw_body, e.headers
        txt = raw_body.decode()
        try:
            return e.code, json.loads(txt) if txt else None
        except json.JSONDecodeError:
            return e.code, txt
    except Exception as e:
        return 0, {"error": str(e)}


def login(base, username, password):
    status, body = call(base, "POST", "/api/v1/auth/login",
                        {"username": username, "password": password})
    assert status == 200, f"login {username} failed on {base}: {status} {body}"
    return body["access_token"]


def seed_lab_samples(db_path, device_id, anchor):
    """Identical lab samples on both DBs: 10 samples at the linear series
    timestamps, lab_value = online value + 0.1. The anchor is passed in so
    both DBs get byte-identical timestamps (a fresh now() per DB could
    differ by a second and shift nearest_delta_min)."""
    con = sqlite3.connect(db_path)
    try:
        for i in range(10):
            t = anchor + timedelta(seconds=60 * i)
            v = 20.0 + 0.5 * i + (0.3 if i % 3 == 0 else -0.2)
            con.execute(
                "INSERT INTO lab_samples (device_id, component_name, sample_no, "
                "lab_value, sampled_at) VALUES (?, 'O2', ?, ?, ?)",
                (device_id, f"S-{i + 1:02d}", round(v + 0.1, 4),
                 t.strftime("%Y-%m-%d %H:%M:%S")))
        con.commit()
    finally:
        con.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--py", default="http://127.0.0.1:8001")
    ap.add_argument("--cpp", default="http://127.0.0.1:18082")
    ap.add_argument("--py-db", default="/tmp/conf_py/aims.db")
    ap.add_argument("--cpp-db", default="/tmp/cpp_stage1_test/aims.db")
    args = ap.parse_args()
    py, cpp = args.py, args.cpp
    admin_py = login(py, "admin", "admin")
    admin_cpp = login(cpp, "admin", "admin")
    viewer_py = login(py, "viewer", "admin")
    viewer_cpp = login(cpp, "viewer", "admin")
    tokens = {"py": {"admin": admin_py, "viewer": viewer_py},
              "cpp": {"admin": admin_cpp, "viewer": viewer_cpp}}

    passed, failed, expected_diffs = 0, [], []

    def check(name, method, path, body=None, user="admin", params=None,
              normalize_keys=None):
        nonlocal passed
        results = {}
        for side, base in (("py", py), ("cpp", cpp)):
            tok = tokens[side].get(user) if user else None
            results[side] = call(base, method, path, body, tok, params)
        (sp, bp), (sc, bc) = results["py"], results["cpp"]
        nbp, nbc = normalize(bp), normalize(bc)
        if normalize_keys:
            # LLM-generated free text (Python temperature 0.3 vs C++ greedy
            # argmax) differs by design; normalize it wherever it occurs,
            # including inside list items (diagnoses list, lab
            # certifications) and nested lists (diagnosis result
            # probable_causes). Everything else is still compared exactly.
            def apply_norm(obj):
                if isinstance(obj, dict):
                    # A "diagnosis" source's title is the LLM diagnosis text
                    # (first 120 chars) — differs by design like "diagnosis".
                    if obj.get("type") == "diagnosis" and "title" in obj:
                        obj = {**obj, "title": "<NORM>"}
                    return {k: ("<NORM>" if k in normalize_keys else apply_norm(v))
                            for k, v in obj.items()}
                if isinstance(obj, list):
                    return [apply_norm(v) for v in obj]
                return obj
            nbp, nbc = apply_norm(nbp), apply_norm(nbc)
        if name == "health":
            nbp = {**nbp, "version": "<VER>"} if isinstance(nbp, dict) else nbp
            nbc = {**nbc, "version": "<VER>"} if isinstance(nbc, dict) else nbc
        if sp == sc and json_equal(nbp, nbc):
            passed += 1
            print(f"PASS {name} [{sp}]")
            return True, bp, bc
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc}")
        if nbp != nbc:
            print(f"  py : {json.dumps(nbp, ensure_ascii=False)[:1200]}")
            print(f"  cpp: {json.dumps(nbc, ensure_ascii=False)[:1200]}")
        return False, bp, bc

    def check_status_only(name, method, path, body=None, user="admin",
                          params=None, want_status=None):
        """Compare status codes only (bodies may legitimately differ)."""
        nonlocal passed
        results = {}
        for side, base in (("py", py), ("cpp", cpp)):
            tok = tokens[side].get(user) if user else None
            results[side] = call(base, method, path, body, tok, params)
        (sp, bp), (sc, bc) = results["py"], results["cpp"]
        ok = sp == sc and (want_status is None or sp == want_status)
        if ok:
            passed += 1
            print(f"PASS {name} [{sp}] (status only)")
            return True, bp, bc
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc} bodies py={str(bp)[:300]} cpp={str(bc)[:300]}")
        return False, bp, bc

    # --- setup: scan + activate models, device + series, KB seed ---
    check("scan-local", "POST", "/api/v1/ai/cores/scan-local")
    check("activate embedding", "POST", "/api/v1/ai/models/active",
          {"kind": "embedding", "core_id": "embedding-bge-small-zh"})
    check("activate llm", "POST", "/api/v1/ai/models/active",
          {"kind": "llm", "core_id": "llm-qwen2.5-0.5b-instruct-q4"})

    anchor = datetime.now(timezone.utc) - timedelta(minutes=31)
    lin = [20.0 + 0.5 * i + (0.3 if i % 3 == 0 else -0.2) for i in range(30)]

    def ingest(base, token, device_code, component, values):
        st, b = call(base, "POST", "/api/v1/devices",
                     {"device_code": device_code, "name": device_code}, token)
        assert st in (200, 201), f"create {device_code} on {base}: {st} {b}"
        dev_id = b["id"]
        for i, v in enumerate(values):
            t = (anchor + timedelta(seconds=60 * i)).strftime("%Y-%m-%dT%H:%M:%S")
            st, b = call(base, "POST", "/api/v1/measurements",
                         {"device_id": dev_id, "component_name": component,
                          "value": v, "time": t}, token)
            assert st == 201, f"ingest {device_code}#{i} on {base}: {st} {b}"
        return dev_id

    devs = {}
    for side, base in (("py", py), ("cpp", cpp)):
        devs[side] = ingest(base, tokens[side]["admin"], "DEV-RAG", "O2", lin)
    assert devs["py"] == devs["cpp"], f"device ids diverged: {devs}"
    dev_id = devs["py"]
    seed_lab_samples(args.py_db, dev_id, anchor)
    seed_lab_samples(args.cpp_db, dev_id, anchor)

    # KB seed via the API (each server embeds with its own bge model).
    for side, base in (("py", py), ("cpp", cpp)):
        tok = tokens[side]["admin"]
        for chunk in CHUNKS:
            st, doc = call(base, "POST", "/api/v1/knowledge/documents",
                           {"title": chunk["doc_title"], "doc_type": "manual"}, tok)
            assert st == 201, f"create doc on {base}: {st} {doc}"
            body = {"document_id": doc["id"], "content": chunk["content"],
                    "device_model": chunk["device_model"],
                    "component": chunk["component"],
                    "solution": chunk["solution"]}
            if "alarm_code" in chunk:
                body["alarm_code"] = chunk["alarm_code"]
            st, ch = call(base, "POST", "/api/v1/knowledge/chunks", body, tok)
            assert st == 201, f"create chunk on {base}: {st} {ch}"

    # --- AI cores / models / mirrors / engine ---
    check("health", "GET", "/health", None, None)
    check("cores-info", "GET", "/api/v1/ai/cores-info")
    check("cores-info no token 401", "GET", "/api/v1/ai/cores-info", None, None)
    check("cores list", "GET", "/api/v1/ai/cores")
    check("download-mirrors GET", "GET", "/api/v1/ai/download-mirrors")
    check("download-mirrors PUT invalid mode 422", "PUT",
          "/api/v1/ai/download-mirrors", {"mode": "bogus"})
    check("download-mirrors PUT auto", "PUT",
          "/api/v1/ai/download-mirrors", {"mode": "auto"})
    check("download-mirrors PUT mirror_first", "PUT",
          "/api/v1/ai/download-mirrors", {"mode": "mirror_first"})
    check("engine", "GET", "/api/v1/ai/engine",
          normalize_keys=["path", "hardware"])
    check("models", "GET", "/api/v1/ai/models")
    check("models recommend", "GET", "/api/v1/ai/models/recommend")
    check("models recommend quality", "GET", "/api/v1/ai/models/recommend",
          None, "admin", {"prefer": "quality"})
    check("models recommend invalid prefer 422", "GET",
          "/api/v1/ai/models/recommend", None, "admin", {"prefer": "bogus"})
    check("models recommend invalid max_params 422", "GET",
          "/api/v1/ai/models/recommend", None, "admin", {"max_params_b": 999})
    check("models active invalid kind 400", "POST", "/api/v1/ai/models/active",
          {"kind": "bogus", "core_id": "x"})
    check("models active unknown core 404", "POST", "/api/v1/ai/models/active",
          {"kind": "llm", "core_id": "llm-does-not-exist"})
    check("models active not downloaded 409", "POST", "/api/v1/ai/models/active",
          {"kind": "llm", "core_id": "llm-qwen2.5-7b-instruct-q4"})
    check("models active viewer 403", "POST", "/api/v1/ai/models/active",
          {"kind": "llm", "core_id": "llm-qwen2.5-0.5b-instruct-q4"}, "viewer")
    check("engines list", "GET", "/api/v1/ai/engines")
    check("engines install unknown 400", "POST",
          "/api/v1/ai/engines/no-such/install")
    check("engines uninstall no confirm 400", "DELETE",
          "/api/v1/ai/engines/llama-cpu")
    check("engines uninstall unknown 400", "DELETE",
          "/api/v1/ai/engines/no-such", None, "admin", {"confirm": "true"})
    ok, _bp, _bc = check_status_only(
        "packages install unknown 400", "POST",
        "/api/v1/ai/packages/no-such-package/install", want_status=400)
    if ok:
        expected_diffs.append(
            "packages install unknown: py dev detail '未知安装包: ...', cpp "
            "frozen-EXE detail '离线安装版不支持在线安装…' (both 400)")
    check("cores download unknown 404", "POST",
          "/api/v1/ai/cores/no-such-core/download")
    check("cores unload unknown 404", "POST", "/api/v1/ai/cores/no-such-core/unload")
    check("cores delete no confirm 400", "DELETE", "/api/v1/ai/cores/no-such-core")
    check("cores delete unknown 404", "DELETE", "/api/v1/ai/cores/no-such-core",
          None, "admin", {"confirm": "true"})
    check("cores content unknown 404", "GET", "/api/v1/ai/cores/no-such-core/content")

    # GET /ai/packages: expected environment divergence (see module docstring).
    results = {}
    for side, base in (("py", py), ("cpp", cpp)):
        results[side] = call(base, "GET", "/api/v1/ai/packages",
                             None, tokens[side]["admin"])
    (sp, bp), (sc, bc) = results["py"], results["cpp"]
    py_llama = [p for p in bp if p["id"] == "llama-cpu"][0]
    cpp_llama = [p for p in bc if p["id"] == "llama-cpu"][0]
    if (sp == sc == 200 and len(bp) == len(bc) == 6
            and py_llama["installed"] is True and py_llama["version"] == "0.2.90"
            and py_llama["installable"] is True
            and cpp_llama["installed"] is True and cpp_llama["version"] is None
            and cpp_llama["installable"] is False and cpp_llama["bundled"] is True):
        passed += 1
        expected_diffs.append(
            "packages: py dev reports installable=true version=0.2.90, "
            "cpp frozen semantics installable=false version=null bundled=true")
        print("PASS packages [expected diff: dev vs frozen semantics]")
    else:
        failed.append("packages")
        print(f"FAIL packages: py={json.dumps(bp)[:600]} cpp={json.dumps(bc)[:600]}")

    # --- RAG recall: the 9 real fixture cases ---
    with open(FIXTURE_PATH, encoding="utf-8") as f:
        cases = json.load(f)
    assert len(cases) == 9, f"fixture has {len(cases)} cases, expected 9"
    overlaps, recalls = {"py": [], "cpp": []}, {"py": 0, "cpp": 0}
    rag_failed = []
    for case in cases:
        q = case["query_text"]
        expected = set(case["expected_chunk_ids"])
        tops = {}
        for side, base in (("py", py), ("cpp", cpp)):
            st, body = call(base, "GET", "/api/v1/knowledge/search", None,
                            tokens[side]["admin"], {"q": q, "limit": 5})
            if st != 200:
                rag_failed.append(f"{case['case_id']} {side} status {st}: {body}")
                tops[side] = []
                continue
            tops[side] = [r["chunk_id"] for r in body]
        # Only 3 chunks exist, so the Top-5 lists are short; Jaccard on
        # the returned sets is the honest overlap (identical lists -> 1.0).
        sp5, sc5 = set(tops["py"][:5]), set(tops["cpp"][:5])
        union = sp5 | sc5
        overlaps["py"].append(len(sp5 & sc5) / len(union) if union else 1.0)
        inter = len(sp5 & sc5)
        for side in ("py", "cpp"):
            if expected & set(tops[side][:5]):
                recalls[side] += 1
        print(f"  {case['case_id']}: py top5={tops['py']} cpp top5={tops['cpp']} "
              f"jaccard={overlaps['py'][-1]:.2f}")
    mean_overlap = sum(overlaps["py"]) / len(overlaps["py"]) if overlaps["py"] else 0.0
    print(f"RAG Top-5 overlap mean: {mean_overlap:.3f} "
          f"(acceptance >= 0.90); recall@5 py={recalls['py']}/9 cpp={recalls['cpp']}/9")
    if mean_overlap >= 0.90 and not rag_failed:
        passed += 1
        print("PASS rag recall overlap >= 0.90")
    else:
        failed.append("rag recall overlap")
        print(f"FAIL rag recall overlap: mean={mean_overlap:.3f} errors={rag_failed}")

    # --- knowledge CRUD / search errors / import ---
    check("knowledge documents list", "GET", "/api/v1/knowledge/documents")
    ok, doc_py, doc_cpp = check(
        "knowledge create document", "POST", "/api/v1/knowledge/documents",
        {"title": "Extra Doc", "doc_type": "manual"})
    doc_id = doc_py["id"] if ok else 4
    check("knowledge get document", "GET", f"/api/v1/knowledge/documents/{doc_id}")
    check("knowledge get document 404", "GET", "/api/v1/knowledge/documents/999")
    check("knowledge list chunks doc1", "GET", "/api/v1/knowledge/documents/1/chunks")
    check("knowledge search missing q 422", "GET", "/api/v1/knowledge/search")
    check("knowledge search limit 422", "GET", "/api/v1/knowledge/search",
          None, "admin", {"q": "methane", "limit": 99})
    check("knowledge search with filters", "GET", "/api/v1/knowledge/search",
          None, "admin", {"q": "flame out", "device_model": "GC-2000",
                          "component": "FID", "alarm_code": "FID_FLAME_OUT",
                          "limit": 5})
    check("knowledge create chunk 404 doc", "POST", "/api/v1/knowledge/chunks",
          {"document_id": 999, "content": "x"})
    check("knowledge delete document", "DELETE",
          f"/api/v1/knowledge/documents/{doc_id}")
    check("knowledge delete document 404", "DELETE",
          "/api/v1/knowledge/documents/999")

    # Import template: compare status + content-type + sheet headers, not
    # raw bytes (Python builds it with pandas/openpyxl, C++ by hand).
    tpl = {}
    for side, base in (("py", py), ("cpp", cpp)):
        st, raw, headers = call(base, "GET",
                                "/api/v1/knowledge/documents/import/template",
                                None, tokens[side]["admin"], raw=True)
        tpl[side] = (st, headers.get("Content-Type", ""), raw)
    (sp, ctp, rawp), (sc, ctc, rawc) = tpl["py"], tpl["cpp"]
    def sheet_headers(raw):
        try:
            import xml.etree.ElementTree as ET
            ns = {"m": "http://schemas.openxmlformats.org/spreadsheetml/2006/main"}
            with zipfile.ZipFile(io.BytesIO(raw)) as z:
                texts = []
                for name in ("xl/sharedStrings.xml",
                             "xl/worksheets/sheet1.xml"):
                    if name not in z.namelist():
                        continue
                    root = ET.fromstring(z.read(name))
                    texts += [t.text for t in root.findall(".//m:t", ns)
                              if t.text is not None]
                return texts
        except Exception as e:
            return [f"ERR {e}"]
    hp, hc = sheet_headers(rawp), sheet_headers(rawc)
    if (sp == sc == 200 and "spreadsheetml" in ctp and "spreadsheetml" in ctc
            and hp == hc and hp[:3] == ["标题", "内容", "类型"]):
        passed += 1
        print(f"PASS knowledge import template [200] headers={hp[:3]}")
    else:
        failed.append("knowledge import template")
        print(f"FAIL knowledge import template: py={sp} {ctp} {hp} cpp={sc} {ctc} {hc}")

    # CSV import via multipart (urllib by hand, same bytes to both sides).
    import uuid
    boundary = "----compare3" + uuid.uuid4().hex
    csv_body = ("标题,内容,类型\r\n"
                "CSV Doc 1,CSV imported content about methane.,manual\r\n"
                "CSV Doc 2,CSV imported content about columns.,sop\r\n").encode("utf-8")
    payload = (f"--{boundary}\r\nContent-Disposition: form-data; name=\"file\"; "
               f"filename=\"import.csv\"\r\nContent-Type: text/csv\r\n\r\n").encode() \
        + csv_body + f"\r\n--{boundary}--\r\n".encode()
    import_res = {}
    for side, base in (("py", py), ("cpp", cpp)):
        req = urllib.request.Request(base + "/api/v1/knowledge/documents/import",
                                     data=payload, method="POST")
        req.add_header("Content-Type", f"multipart/form-data; boundary={boundary}")
        req.add_header("Authorization", "Bearer " + tokens[side]["admin"])
        try:
            with urllib.request.urlopen(req, timeout=300) as resp:
                import_res[side] = (resp.status, json.loads(resp.read().decode()))
        except urllib.error.HTTPError as e:
            import_res[side] = (e.code, json.loads(e.read().decode()))
    (sp, bp), (sc, bc) = import_res["py"], import_res["cpp"]
    if sp == sc == 201 and json_equal(normalize(bp), normalize(bc)):
        passed += 1
        print(f"PASS knowledge import csv [201] {json.dumps(bp, ensure_ascii=False)[:300]}")
    else:
        failed.append("knowledge import csv")
        print(f"FAIL knowledge import csv: py={sp} {bp} cpp={sc} {bc}")

    # --- chat (structural only: greedy vs temperature 0.3) ---
    for label, body in (("chat plain", {"message": "What is the GC-2000 status?"}),
                        ("chat rag", {"message": "Methane reading is high, what should I check?",
                                      "use_rag": True})):
        res = {}
        for side, base in (("py", py), ("cpp", cpp)):
            res[side] = call(base, "POST", "/api/v1/ai/chat", body,
                             tokens[side]["admin"])
        (sp, bp), (sc, bc) = res["py"], res["cpp"]
        ok = (sp == sc == 200 and isinstance(bp, dict) and isinstance(bc, dict)
              and bp.get("session_id") == bc.get("session_id")
              and isinstance(bp.get("answer"), str) and bp["answer"]
              and bp.get("answer") == bp.get("reply")
              and isinstance(bc.get("answer"), str) and bc["answer"]
              and bc.get("answer") == bc.get("reply")
              and isinstance(bp.get("sources"), list)
              and isinstance(bc.get("sources"), list))
        if ok:
            passed += 1
            print(f"PASS {label} [200] (structural; answer differs by design)")
        else:
            failed.append(label)
            print(f"FAIL {label}: py={sp} {str(bp)[:400]} cpp={sc} {str(bc)[:400]}")
    check("chat no token 401", "POST", "/api/v1/ai/chat",
          {"message": "hi"}, None)
    check("chat viewer 403", "POST", "/api/v1/ai/chat",
          {"message": "hi"}, "viewer")

    # --- AI Studio (narratives are LLM-generated: normalize the text,
    # compare structure + the deterministic fields) ---
    # SOP content is the LLM narration (same role as "narrative" in the ROI /
    # analysis-read results); the SOP response field is "content", not
    # "narrative". "generated_by" / "notes" are normalized too: whether the
    # LLM text is accepted (llm) or discarded (template + note) depends on
    # the sampled wording (Python temperature 0.3 vs C++ greedy), so the two
    # sides can legitimately disagree — same as lab certify below. The
    # accept/discard logic itself (ungrounded_numbers) is covered
    # deterministically by the unit tests; title / sources / context /
    # status are still compared exactly.
    check("sop generate", "POST", "/api/v1/ai/sop/generate",
          {"device_id": dev_id, "component_name": "O2",
           "sop_type": "Calibration", "lang": "zh"},
          normalize_keys=["content", "generated_by", "notes"])
    check("sop generate bad type 400", "POST", "/api/v1/ai/sop/generate",
          {"device_id": dev_id, "component_name": "O2", "sop_type": "bogus"})
    check("roi generate", "POST", "/api/v1/ai/roi/generate",
          {"device_id": dev_id, "period_months": 12},
          normalize_keys=["narrative", "generated_by", "notes"])
    check("analysis read inline", "POST", "/api/v1/ai/analysis/read",
          {"series": {"O2": [20.0, 20.1, 20.2, 20.3, 20.4, 20.5, 20.6, 20.7,
                            20.8, 20.9]}},
          normalize_keys=["narrative", "generated_by", "notes"])
    # "generated_by" and "notes" are normalized too, same reason as lab
    # certify below: whether the LLM text is accepted (llm) or discarded
    # (extractive + note) depends on the sampled wording (Python
    # temperature 0.3 vs C++ greedy), so the two sides can legitimately
    # disagree. The accept/discard logic itself (ungrounded_numbers) is
    # covered deterministically by the unit tests; sources, grounded and
    # live_context_used are still compared exactly.
    check("knowledge ask", "POST", "/api/v1/ai/knowledge/ask",
          {"question": "Methane reading is high, what should I check?"},
          normalize_keys=["answer", "generated_by", "notes"])
    check("lab compare", "POST", "/api/v1/lab/analysis-compare",
          {"device_id": dev_id, "component_name": "O2",
           "window_minutes": 30, "aggregate": "mean"})
    check("lab compare bad window 422", "POST", "/api/v1/lab/analysis-compare",
          {"device_id": dev_id, "component_name": "O2", "window_minutes": 0})
    check("lab certify unknown criteria 400", "POST", "/api/v1/lab/certify",
          {"device_id": dev_id, "component_name": "O2",
           "criteria": {"bogus_key": 1}})
    # "narrative" is LLM-generated (already normalized here). "generated_by"
    # and "notes" are normalized too: accept-vs-discard of the LLM text
    # depends on the sampled wording (temperature 0.3 vs greedy), so the two
    # sides can legitimately disagree — Python may discard (template + note)
    # while C++ accepts (llm). The ungrounded_numbers logic itself is covered
    # deterministically by the unit tests; the persisted checks/scores/status
    # below are still compared exactly.
    check("lab certify", "POST", "/api/v1/lab/certify",
          {"device_id": dev_id, "component_name": "O2",
           "window_minutes": 30, "persist": True},
          normalize_keys=["narrative", "generated_by", "notes"])
    # The stored narrative is the same LLM-generated text the certify check
    # already normalizes; "generated_by" is normalized too because the
    # stored value (template vs llm) is the accept/discard outcome of the
    # certify call, which legitimately differs by sampling (see lab
    # certify above). The rest (checks, scores, statuses, key sets) is
    # compared exactly.
    check("lab certifications", "GET", "/api/v1/lab/certifications",
          None, "admin", {"device_id": dev_id}, normalize_keys=["narrative", "generated_by"])
    check("lab certifications latest", "GET", "/api/v1/lab/certifications",
          None, "admin", {"device_id": dev_id, "latest": "true"},
          normalize_keys=["narrative", "generated_by"])


    # --- diagnose + feedback flow (diagnosis text is LLM-generated:
    # normalize it, compare the rest) ---
    ok, diag_py, diag_cpp = check(
        "diagnose ok", "POST", "/api/v1/ai/diagnose",
        {"device_id": dev_id, "component_name": "O2"},
        normalize_keys=["diagnosis"])
    diag_id = diag_py["id"] if ok else 1
    check("diagnose device 404", "POST", "/api/v1/ai/diagnose",
          {"device_id": 999, "component_name": "O2"})
    # "diagnosis" is the LLM-generated text the "diagnose ok" check already
    # normalizes; the stored row (evidence, confidence, confirm fields) is
    # compared exactly.
    check("diagnoses list", "GET", "/api/v1/ai/diagnoses",
          None, "admin", {"device_id": dev_id}, normalize_keys=["diagnosis"])
    check("diagnosis get", "GET", f"/api/v1/ai/diagnoses/{diag_id}",
          normalize_keys=["diagnosis"])
    check("diagnosis get 404", "GET", "/api/v1/ai/diagnoses/999")
    check("diagnosis result", "GET", f"/api/v1/ai/diagnoses/{diag_id}/result",
          normalize_keys=["diagnosis", "probable_causes"])
    check("feedback pending", "GET", "/api/v1/ai/feedback/pending")
    check("feedback bad verdict 422", "POST",
          f"/api/v1/ai/diagnoses/{diag_id}/feedback", {"verdict": "bogus"})
    check("feedback ok", "POST", f"/api/v1/ai/diagnoses/{diag_id}/feedback",
          {"verdict": "correct"})
    check("feedback pending after", "GET", "/api/v1/ai/feedback/pending")
    check("feedback stats", "GET", "/api/v1/ai/feedback/stats",
          None, "admin", {"component_name": "O2"})
    check("feedback stats missing component 422", "GET",
          "/api/v1/ai/feedback/stats")
    check("confirm MODIFIED no cause 422", "POST",
          f"/api/v1/ai/diagnoses/{diag_id}/confirm",
          {"confirm_status": "MODIFIED"})
    check("confirm ok", "POST", f"/api/v1/ai/diagnoses/{diag_id}/confirm",
          {"confirm_status": "CONFIRMED"}, normalize_keys=["diagnosis"])
    check("confirm bad status 422", "POST",
          f"/api/v1/ai/diagnoses/{diag_id}/confirm",
          {"confirm_status": "BOGUS"})

    # --- device search / select / facets / context ---
    check("devices search", "GET", "/api/v1/ai/devices/search",
          None, "admin", {"q": "DEV-RAG"})
    check("devices search no q", "GET", "/api/v1/ai/devices/search")
    check("devices select", "POST", "/api/v1/ai/devices/select",
          {"components": ["O2"], "limit": 5})
    check("devices select viewer 403", "POST", "/api/v1/ai/devices/select",
          {"components": ["O2"]}, "viewer")
    check("devices facets", "GET", "/api/v1/ai/devices/facets")
    check("device context", "GET", f"/api/v1/ai/devices/{dev_id}/context")
    check("device context 404", "GET", "/api/v1/ai/devices/999/context")

    # --- unload at the very end (embedding/LLM handles no longer needed) ---
    check("cores unload embedding", "POST",
          "/api/v1/ai/cores/embedding-bge-small-zh/unload")
    check("cores unload llm", "POST",
          "/api/v1/ai/cores/llm-qwen2.5-0.5b-instruct-q4/unload")

    total = passed + len(failed)
    print(f"\n{passed} passed, {len(failed)} failed out of {total} "
          f"(max float diff {MAX_DIFF['value']:.3g} at {MAX_DIFF['where']})")
    print(f"RAG Top-5 overlap mean {mean_overlap:.3f}; "
          f"recall@5 py={recalls['py']}/9 cpp={recalls['cpp']}/9")
    if expected_diffs:
        print("EXPECTED DIFFS:", "; ".join(expected_diffs))
    if failed:
        print("FAILED:", ", ".join(failed))
        sys.exit(1)


if __name__ == "__main__":
    main()
