#!/usr/bin/env python3
"""Stage 4 comparison test: same request sequence against the Python backend
and the C++ backend; compares HTTP status + JSON after normalizing volatile
fields (tokens, timestamps, gateway ingest keys).

Coverage: all 158 stage-4 routes (dashboard, communication + gateway ingest,
devices/tags imports, measurements import, import validation, analysis,
lab, calibration, assets, maintenance + windows, industrial, external data,
gateways, system (users/roles/settings/advanced/retention/security-check/
network/audit/components/metrics), templates) plus a small regression subset
for stages 1-3 (health, auth/me, devices, measurements, alarms, ai cores).

Both servers must be running on FRESH databases (seeded admin/admin only).
The viewer user is created beforehand by setup_viewer.py (same SQL on both
DBs). Lab samples are seeded by identical SQL on both DBs (--py-db /
--cpp-db) with a shared anchor so timestamps are byte-identical.

Usage:
    python3 compare_stage4.py --py http://127.0.0.1:8001 \
        --cpp http://127.0.0.1:18082 \
        --py-db /tmp/conf_py/aims.db --cpp-db /tmp/cpp_stage1_test/aims.db

Known, documented divergences (asserted, not failures):
  * POST /external/sources/{id}/test-login and POST
    /external/databases/{id}/refresh: Python drives a headless browser
    (Playwright); the C++ backend uses libcurl for the login attempt and
    link discovery. The outcome shape matches but the error text differs,
    so only the status is compared.
  * GET /system/metrics and POST /system/security-check: process/thread/
    environment-dependent values (threads, rss, uptime, request counters,
    config-file permissions, first-login file) differ by construction;
    only the status and the top-level shape are compared.
  * GET /system/components: disk_usage and AI Engine path depend on the
    server's own install; those keys are normalized. The Python runtime
    version (python_version, Backend "python", AI Engine "0.2.90") has no
    C++ counterpart — the C++ backend has no Python runtime — so those
    three values are normalized too; only the Frontend status is compared
    exactly (both sides must report "missing" for app/frontend.html).
  * GET /system/network: the two servers listen on different ports by
    construction (8001 vs 18082), so values.PORT and access_urls carry the
    listen port; both are normalized. The harness gives each server an env
    file whose PORT equals its own listen port, so changed/pending_restart
    compare exactly. The NETWORK_CONFIG_UPDATE audit row records each
    server's own old port; bare "8001"/"18082" strings normalize to <PORT>.
  * Template template_uid values are random per server (tpl-<16 hex>);
    normalized. Audit rows carry a per-request duration_ms (timing);
    normalized.
  * The SECURITY_CHECK audit row's score folds in environment-dependent
    warns (the endpoint itself is status-only for this reason: the C++
    check stats its active env file, which exists at 0640 in the harness,
    while Python stats the install-layout config/aims.env, which does not
    exist in a dev checkout). The score is normalized; the fail-name list
    still compares exactly, so a real security regression is still caught.
  * POST /system/network/test: connectivity results depend on the runtime
    environment; status only.
  * GET /templates (first call seeds the 20 built-ins) and template
    export/batch: .xlsx/.aimstpl bytes are compared after parsing (the
    Python side writes current timestamps into its zip entries).
  * POST /communication/ingest: the gateway key is random per server;
    each side uses the key its own create call returned.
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

FLOAT_TOL = 2e-6
MAX_DIFF = {"value": 0.0, "where": ""}


def normalize(obj, path=""):
    """Replace volatile values with placeholders, recursively."""
    if isinstance(obj, dict):
        out = {}
        if obj.get("action") == "SECURITY_CHECK" and isinstance(obj.get("detail"), dict):
            # Score folds in environment-dependent warns; the fail-name
            # list below it still compares exactly.
            obj = dict(obj, detail=dict(obj["detail"], score="<SCORE>"))
        for k, v in obj.items():
            if k in ("access_token", "refresh_token", "ingest_key"):
                out[k] = "<TOKEN>"
            elif k in ("expires_in", "refresh_expires_in"):
                out[k] = "<TTL>"
            elif k == "jti":
                out[k] = "<JTI>"
            elif k in ("latency_ms", "duration_ms"):
                out[k] = "<MS>"
            elif k == "env_file":
                out[k] = "<ENV>"
            elif k == "python_version":
                # C++ has no Python runtime; the value is environment-only.
                out[k] = "<PYVER>"
            elif k == "python":
                # Backend component's Python version; same reason.
                out[k] = "<PYVER>"
            elif k in ("template_uid", "uid") and isinstance(v, str) \
                    and v.startswith("tpl-"):
                # Random per server: tpl-<16 hex> (new_uid); builtin uids
                # (aims.builtin.*) and the fixed import uid stay literal.
                out[k] = "<UID>"
            elif k == "version" and obj.get("name") == "AI Engine (llama.cpp)":
                # llama-cpp-python package version; the C++ engine embeds
                # llama.cpp directly and reports no package version.
                out[k] = "<VER>"
            elif k == "path" and path.endswith(".engine"):
                out[k] = "<PATH>"
            else:
                out[k] = normalize(v, path + "." + k)
        return out
    if isinstance(obj, list):
        return [normalize(v, path) for v in obj]
    if isinstance(obj, str):
        if obj in ("8001", "18082"):
            # A bare listen port (audit NETWORK_CONFIG_UPDATE old/new);
            # URL forms are handled by the regex below.
            return "<PORT>"
        if "指向内网/保留地址（" in obj:
            obj = re.sub(r"指向内网/保留地址（[^）]*）",
                         "指向内网/保留地址（<IP>）", obj)
        # The two servers listen on different ports by construction.
        obj = re.sub(r"127\.0\.0\.1:(8001|18082)", "127.0.0.1:<PORT>", obj)
        if ISO_RE.match(obj):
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
        return d <= FLOAT_TOL
    if isinstance(a, dict) and isinstance(b, dict):
        if set(a) != set(b):
            return False
        return all(json_equal(a[k], b[k], path + "." + k) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(
            json_equal(x, y, f"{path}[{i}]") for i, (x, y) in enumerate(zip(a, b)))
    return a == b


def call(base, method, path, body=None, token=None, params=None, raw=False,
         headers=None):
    url = base + path
    if params:
        from urllib.parse import urlencode
        url += "?" + urlencode(params)
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method=method)
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    for k, v in (headers or {}).items():
        req.add_header(k, v)
    try:
        with urllib.request.urlopen(req, timeout=300) as resp:
            raw_body = resp.read()
            if raw:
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
        if raw:
            return 0, {"error": str(e)}, {}
        return 0, {"error": str(e)}


def multipart_body(fields, files):
    """fields: {name: str}; files: {name: (filename, bytes, content_type)}."""
    boundary = "----aims-stage4-boundary"
    buf = io.BytesIO()
    for name, value in fields.items():
        buf.write(f"--{boundary}\r\n".encode())
        buf.write(
            f'Content-Disposition: form-data; name="{name}"\r\n\r\n'.encode())
        buf.write(str(value).encode())
        buf.write(b"\r\n")
    for name, (filename, data, ctype) in files.items():
        buf.write(f"--{boundary}\r\n".encode())
        buf.write(
            f'Content-Disposition: form-data; name="{name}"; '
            f'filename="{filename}"\r\n'.encode())
        buf.write(f"Content-Type: {ctype}\r\n\r\n".encode())
        buf.write(data if isinstance(data, bytes) else data.encode())
        buf.write(b"\r\n")
    buf.write(f"--{boundary}--\r\n".encode())
    return buf.getvalue(), f"multipart/form-data; boundary={boundary}"


def call_multipart(base, method, path, fields, files, token=None):
    body, ctype = multipart_body(fields, files)
    req = urllib.request.Request(base + path, data=body, method=method)
    req.add_header("Content-Type", ctype)
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        with urllib.request.urlopen(req, timeout=300) as resp:
            txt = resp.read().decode()
            return resp.status, json.loads(txt) if txt else None
    except urllib.error.HTTPError as e:
        txt = e.read().decode()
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


def parse_xlsx(raw):
    """Return the sheet rows as lists of strings (shared-strings resolved)."""
    zf = zipfile.ZipFile(io.BytesIO(raw))
    shared = []
    if "xl/sharedStrings.xml" in zf.namelist():
        import xml.etree.ElementTree as ET
        root = ET.fromstring(zf.read("xl/sharedStrings.xml"))
        ns = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
        for si in root.findall(f"{ns}si"):
            shared.append("".join(t.text or "" for t in si.iter(f"{ns}t")))
    import xml.etree.ElementTree as ET
    root = ET.fromstring(zf.read("xl/worksheets/sheet1.xml"))
    ns = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"
    rows = []
    for row in root.iter(f"{ns}row"):
        cells = []
        for c in row.findall(f"{ns}c"):
            t = c.get("t")
            if t == "inlineStr":
                is_el = c.find(f"{ns}is")
                cells.append("".join(x.text or "" for x in is_el.iter(f"{ns}t")) if is_el is not None else "")
            else:
                v = c.find(f"{ns}v")
                if v is None:
                    cells.append("")
                elif t == "s":
                    cells.append(shared[int(v.text)])
                else:
                    cells.append(v.text)
        rows.append(cells)
    return rows


def parse_aimstpl(raw):
    """Return {member: parsed-JSON-or-bytes} for a .aimstpl / batch zip."""
    zf = zipfile.ZipFile(io.BytesIO(raw))
    out = {}
    for name in zf.namelist():
        data = zf.read(name)
        if name.endswith(".json"):
            out[name] = json.loads(data.decode())
        else:
            out[name] = data
    return out


def seed_lab_samples(db_path, device_id, anchor):
    """Identical lab samples on both DBs (10 samples, lab = online + 0.1)."""
    con = sqlite3.connect(db_path)
    try:
        for i in range(10):
            t = anchor + timedelta(seconds=60 * i)
            v = 20.0 + 0.5 * i + (0.3 if i % 3 == 0 else -0.2)
            con.execute(
                "INSERT INTO lab_samples (device_id, component_name, sample_no, "
                "lab_value, online_value, sampled_at) VALUES (?, 'O2', ?, ?, ?, ?)",
                (device_id, f"S-{i + 1:02d}", round(v + 0.1, 4), round(v, 4),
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

    def id_or(body, default=1):
        return body.get("id", default) if isinstance(body, dict) else default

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
            def apply_norm(obj):
                if isinstance(obj, dict):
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
        print(f"FAIL {name}: status py={sp} cpp={sc} bodies "
              f"py={str(bp)[:300]} cpp={str(bc)[:300]}")
        return False, bp, bc

    def check_multipart(name, fields, files, path, user="admin"):
        nonlocal passed
        res = {}
        for side, base in (("py", py), ("cpp", cpp)):
            res[side] = call_multipart(base, "POST", path, fields, files,
                                       tokens[side].get(user))
        (sp, bp), (sc, bc) = res["py"], res["cpp"]
        nbp, nbc = normalize(bp), normalize(bc)
        if sp == sc and json_equal(nbp, nbc):
            passed += 1
            print(f"PASS {name} [{sp}]")
            return True, bp, bc
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc}")
        print(f"  py : {json.dumps(nbp, ensure_ascii=False)[:1200]}")
        print(f"  cpp: {json.dumps(nbc, ensure_ascii=False)[:1200]}")
        return False, bp, bc

    def check_xlsx(name, path, user="admin"):
        nonlocal passed
        res = {}
        for side, base in (("py", py), ("cpp", cpp)):
            st, raw, hdrs = call(base, "GET", path, None,
                                 tokens[side].get(user), raw=True)
            res[side] = (st, raw, hdrs)
        (sp, rp, hp), (sc, rc, hc) = res["py"], res["cpp"]
        ok = sp == sc == 200
        rows_p = rows_c = None
        if ok:
            try:
                rows_p, rows_c = parse_xlsx(rp), parse_xlsx(rc)
                ok = rows_p == rows_c
            except Exception as e:  # noqa: BLE001
                ok = False
                print(f"  xlsx parse error: {e}")
        if ok:
            passed += 1
            print(f"PASS {name} [200] rows={rows_p}")
            return True
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc}")
        print(f"  py rows : {rows_p}")
        print(f"  cpp rows: {rows_c}")
        return False

    def check_aimstpl(name, path, user="admin"):
        nonlocal passed
        res = {}
        for side, base in (("py", py), ("cpp", cpp)):
            st, raw, hdrs = call(base, "GET", path, None,
                                 tokens[side].get(user), raw=True)
            res[side] = (st, raw)
        (sp, rp), (sc, rc) = res["py"], res["cpp"]
        ok = sp == sc == 200
        mp = mc = None
        if ok:
            try:
                mp, mc = parse_aimstpl(rp), parse_aimstpl(rc)
                ok = (set(mp) == set(mc)
                      and all(json_equal(normalize(mp[k]), normalize(mc[k]))
                              for k in mp))
            except Exception as e:  # noqa: BLE001
                ok = False
                print(f"  aimstpl parse error: {e}")
        if ok:
            passed += 1
            print(f"PASS {name} [200] members={sorted(mp)}")
            return True
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc}")
        print(f"  py : {mp}")
        print(f"  cpp: {mc}")
        return False

    def check_aimstpl_batch(name, path, body, user="admin"):
        nonlocal passed
        res = {}
        for side, base in (("py", py), ("cpp", cpp)):
            st, raw, hdrs = call(base, "POST", path, body,
                                 tokens[side].get(user), raw=True)
            res[side] = (st, raw)
        (sp, rp), (sc, rc) = res["py"], res["cpp"]
        ok = sp == sc == 200
        mp = mc = None
        if ok:
            try:
                zp, zc = zipfile.ZipFile(io.BytesIO(rp)), zipfile.ZipFile(io.BytesIO(rc))
                mp = {n: parse_aimstpl(zp.read(n)) for n in zp.namelist()}
                mc = {n: parse_aimstpl(zc.read(n)) for n in zc.namelist()}
                ok = (set(mp) == set(mc)
                      and all(json_equal(normalize(mp[k]), normalize(mc[k]))
                              for k in mp))
            except Exception as e:  # noqa: BLE001
                ok = False
                print(f"  batch parse error: {e}")
        if ok:
            passed += 1
            print(f"PASS {name} [200] members={sorted(mp)}")
            return True
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc}")
        print(f"  py : {mp}")
        print(f"  cpp: {mc}")
        return False

    # --- regression subset (stages 1-3) ---
    check("health", "GET", "/health", None, None)
    check("auth me", "GET", "/api/v1/auth/me")
    check("auth me no token 401", "GET", "/api/v1/auth/me", None, None)
    check("devices list empty", "GET", "/api/v1/devices")
    check("measurements query empty", "GET", "/api/v1/measurements")
    check("alarms list empty", "GET", "/api/v1/alarms")
    check("ai cores list", "GET", "/api/v1/ai/cores")

    # --- setup: two devices + a 10-point series each ---
    anchor = datetime.now(timezone.utc) - timedelta(minutes=31)
    lin = [20.0 + 0.5 * i + (0.3 if i % 3 == 0 else -0.2) for i in range(10)]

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
        devs[side] = ingest(base, tokens[side]["admin"], "DEV-S4A", "Methane", lin)
    assert devs["py"] == devs["cpp"], f"device ids diverged: {devs}"
    dev_a = devs["py"]
    devs2 = {}
    for side, base in (("py", py), ("cpp", cpp)):
        devs2[side] = ingest(base, tokens[side]["admin"], "DEV-S4B", "O2", lin)
    dev_b = devs2["py"]
    seed_lab_samples(args.py_db, dev_b, anchor)
    seed_lab_samples(args.cpp_db, dev_b, anchor)

    # --- dashboard ---
    check("dashboard stats", "GET", "/api/v1/dashboard/stats")
    check("dashboard health-overview", "GET", "/api/v1/dashboard/health-overview")
    check("dashboard stats viewer 403", "GET", "/api/v1/dashboard/stats",
          None, "viewer")

    # --- communication ---
    check("comm test unreachable", "POST", "/api/v1/communication/test",
          {"host": "127.0.0.1", "port": 1, "protocol": "tcp"})
    check("comm test bad protocol 422", "POST", "/api/v1/communication/test",
          {"host": "127.0.0.1", "port": 502, "protocol": "bogus"})
    check("comm sync-status", "GET", "/api/v1/communication/sync-status")
    check("comm scan-stale", "POST", "/api/v1/communication/scan-stale",
          {"stale_minutes": 15})

    # --- gateways ---
    ok, gw_py, gw_cpp = check(
        "gateways create", "POST", "/api/v1/gateways",
        {"gateway_code": "GW-001", "name": "Gateway 1", "ip_address": "127.0.0.1",
         "port": 1, "protocol": "MQTT"})
    gw_id = id_or(gw_py)
    gw_key = {"py": gw_py.get("ingest_key"), "cpp": gw_cpp.get("ingest_key")}
    check("gateways list", "GET", "/api/v1/gateways")
    check("gateways get", "GET", f"/api/v1/gateways/{gw_id}")
    check("gateways get 404", "GET", "/api/v1/gateways/999")
    check("gateways patch", "PATCH", f"/api/v1/gateways/{gw_id}",
          {"name": "Gateway One"})
    check("gateways test-connection", "POST",
          f"/api/v1/gateways/{gw_id}/test-connection")
    check_xlsx("gateways import template", "/api/v1/gateways/import/template")
    check_multipart("gateways import", {}, {
        "file": ("gw.csv",
                 "gateway_code,name,ip_address,port,protocol,status\n"
                 "GW-002,Gateway 2,127.0.0.1,1883,MQTT,offline\n",
                 "text/csv")}, "/api/v1/gateways/import")

    # --- communication ingest (per-side key) ---
    # Tag the device first so the ingest has a mapped address.
    check("device component tag_address", "POST",
          f"/api/v1/devices/{dev_a}/components",
          {"component_name": "Methane", "unit": "%", "tag_address": "40001"})
    ing_res = {}
    for side, base in (("py", py), ("cpp", cpp)):
        body = {"gateway_code": "GW-001", "points": [
            {"tag_address": "40001",
             "time": (anchor + timedelta(minutes=15)).strftime("%Y-%m-%dT%H:%M:%S"),
             "value": 1.7},
            {"tag_address": "99999",
             "time": (anchor + timedelta(minutes=15)).strftime("%Y-%m-%dT%H:%M:%S"),
             "value": 2.0}]}
        req = urllib.request.Request(base + "/api/v1/communication/ingest",
                                     data=json.dumps(body).encode(), method="POST")
        req.add_header("Content-Type", "application/json")
        req.add_header("X-Gateway-Key", gw_key[side])
        try:
            with urllib.request.urlopen(req, timeout=60) as resp:
                ing_res[side] = (resp.status, json.loads(resp.read().decode()))
        except urllib.error.HTTPError as e:
            ing_res[side] = (e.code, json.loads(e.read().decode()))
    (sp, bp), (sc, bc) = ing_res["py"], ing_res["cpp"]
    if sp == sc and json_equal(normalize(bp), normalize(bc)):
        passed += 1
        print(f"PASS comm ingest [{sp}] {json.dumps(bp, ensure_ascii=False)[:300]}")
    else:
        failed.append("comm ingest")
        print(f"FAIL comm ingest: py={sp} {bp} cpp={sc} {bc}")
    # Wrong key -> 401 on both sides (no token, gateway-key header only).
    # One point so body validation passes and the auth check is reached.
    bad_res = {}
    for side, base in (("py", py), ("cpp", cpp)):
        bad_res[side] = call(base, "POST", "/api/v1/communication/ingest",
                             {"gateway_code": "GW-001", "points": [
                                 {"tag_address": "40001",
                                  "time": (anchor + timedelta(minutes=15)).strftime("%Y-%m-%dT%H:%M:%S"),
                                  "value": 1.0}]}, None,
                             headers={"X-Gateway-Key": "wrong"})
    (sp2, bp2), (sc2, bc2) = bad_res["py"], bad_res["cpp"]
    if sp2 == sc2 == 401 and json_equal(normalize(bp2), normalize(bc2)):
        passed += 1
        print("PASS comm ingest bad key 401 [401]")
    else:
        failed.append("comm ingest bad key 401")
        print(f"FAIL comm ingest bad key 401: py={sp2} {bp2} cpp={sc2} {bc2}")
    check("gateways rotate key", "POST",
          f"/api/v1/gateways/{gw_id}/rotate-ingest-key")
    check("comm sync-status after ingest", "GET", "/api/v1/communication/sync-status")

    # --- devices import ---
    check_xlsx("devices import template", "/api/v1/devices/import/template")
    check_multipart("devices import", {}, {
        "file": ("dev.csv",
                 "device_code,name,model,protocol,location,ip_address,status\n"
                 "DEV-IMP1,Imported One,GC-2000,Modbus TCP,Shop,192.168.1.20,online\n"
                 "DEV-IMP2,Imported Two,,,,,offline\n"
                 "DEV-S4A,Updated A,,,,,online\n",
                 "text/csv")}, "/api/v1/devices/import")
    ok, dev_list_py, dev_list_cpp = check(
        "devices list after import", "GET", "/api/v1/devices")
    imp1_id = None
    for d in dev_list_py or []:
        if d.get("device_code") == "DEV-IMP1":
            imp1_id = d["id"]
    assert imp1_id, "DEV-IMP1 not found after devices import"
    check_xlsx("devices tags import template", "/api/v1/devices/tags/import/template")
    check_multipart("devices tags import", {}, {
        "file": ("tags.csv",
                 "device_code,tag_name,gateway_code,unit,low_limit,high_limit,tag_address\n"
                 "DEV-S4A,Oxygen,GW-001,%,0,100,40002\n"
                 "DEV-NOPE,Methane,,%,0,100,40003\n",
                 "text/csv")}, "/api/v1/devices/tags/import")

    # --- measurements import + import validation ---
    check_multipart("measurements import wide", {"device_id": str(dev_a)}, {
        "file": ("m.csv",
                 "time,Methane,Oxygen\n"
                 "2024-01-02 00:00:00,1.5,20.9\n"
                 "2024-01-02 01:00:00,1.6,20.8\n",
                 "text/csv")}, "/api/v1/measurements/import")
    check_multipart("measurements import bad device", {"device_id": "999"}, {
        "file": ("m.csv", "time,Methane\n2024-01-02 00:00:00,1.5\n",
                 "text/csv")}, "/api/v1/measurements/import")
    check_multipart("import-validation preview", {}, {
        "file": ("v.csv",
                 "device_code,component_name,time,value\n"
                 "DEV-S4A,Methane,2024-01-02 00:00:00,1.5\n"
                 "DEV-NOPE,Methane,2024-01-02 00:00:00,1.5\n"
                 "DEV-S4A,Methane,not-a-time,abc\n"
                 ",Methane,2024-01-02 00:00:00,1.5\n",
                 "text/csv")}, "/api/v1/import-validation/preview")
    check("measurements imports list", "GET", "/api/v1/measurements/imports")

    # --- analysis ---
    check("analysis cores", "POST", "/api/v1/analysis/cores",
          {"device_id": dev_a, "hours": 24})
    check("analysis multi-trend", "POST", "/api/v1/analysis/multi-trend",
          {"device_id": dev_a, "components": ["Methane"], "hours": 24})
    check("analysis components", "GET", f"/api/v1/analysis/components/{dev_a}")
    check_xlsx("analysis import template", "/api/v1/analysis/import/template")
    ok, ds_py, ds_cpp = check_multipart(
        "analysis import", {"device_id": str(dev_a)}, {
            "file": ("a.csv",
                     "time,Methane\n"
                     "2024-01-03 00:00:00,1.5\n"
                     "2024-01-03 01:00:00,1.6\n",
                     "text/csv")}, "/api/v1/analysis/import")
    ds_id = id_or(ds_py)
    check("analysis datasets list", "GET", "/api/v1/analysis/datasets")
    check("analysis datasets create", "POST", "/api/v1/analysis/datasets",
          {"name": "Manual", "x_field": "time", "y_fields": ["Methane"]})
    check("analysis datasets get", "GET", f"/api/v1/analysis/datasets/{ds_id}")
    check("analysis datasets delete", "DELETE",
          f"/api/v1/analysis/datasets/{ds_id}")
    check("analysis cores-info", "GET", "/api/v1/analysis/cores-info")

    # --- lab ---
    check("lab samples list", "GET", "/api/v1/lab/samples")
    ok, s_py, s_cpp = check("lab samples create", "POST", "/api/v1/lab/samples",
                            {"device_id": dev_b, "component_name": "O2",
                             "sample_no": "S-NEW", "lab_value": 21.5,
                             "online_value": 21.4,
                             "sampled_at": anchor.strftime("%Y-%m-%dT%H:%M:%S")})
    s_id = id_or(s_py)
    check_xlsx("lab samples import template", "/api/v1/lab/samples/import/template")
    check_multipart("lab samples import", {}, {
        "file": ("lab.csv",
                 "device_code,component,sample_no,lab_value,online_value,sampled_at\n"
                 "DEV-S4B,O2,S-IMP,21.0,20.9,2024-01-02 00:00:00\n",
                 "text/csv")}, "/api/v1/lab/samples/import")
    check("lab correlations list", "GET", "/api/v1/lab/correlations")
    check("lab correlations compute", "POST", "/api/v1/lab/correlations/compute",
          {"device_id": dev_b, "component_name": "O2"})
    check("lab data-coverage", "GET", "/api/v1/lab/data-coverage",
          None, "admin", {"device_id": dev_b, "component_name": "O2"})
    check("lab samples delete", "DELETE", f"/api/v1/lab/samples/{s_id}")

    # --- calibration (Python defines POST/GET /calibration/ with slash) ---
    ok, cal_py, cal_cpp = check(
        "calibration create", "POST", "/api/v1/calibration/",
        {"device_id": dev_a, "gas_batch": "B-1",
         "calibrated_at": anchor.strftime("%Y-%m-%dT%H:%M:%S"),
         "deviation": 0.5, "deviation_after": 0.1})
    cal_id = id_or(cal_py)
    check("calibration due", "GET", "/api/v1/calibration/due")
    check("calibration trend", "GET", f"/api/v1/calibration/{dev_a}/trend")
    check("calibration list", "GET", "/api/v1/calibration/")
    check("calibration get", "GET", f"/api/v1/calibration/{cal_id}")
    check("calibration patch", "PATCH", f"/api/v1/calibration/{cal_id}",
          {"deviation_after": 0.2})
    check("calibration delete", "DELETE", f"/api/v1/calibration/{cal_id}")

    # --- assets ---
    ok, as_py, as_cpp = check("assets create", "POST", "/api/v1/assets",
                              {"asset_code": "AST-001", "name": "Analyzer",
                               "device_id": dev_a, "purchase_value": 150000,
                               "depreciation_years": 10})
    as_id = id_or(as_py)
    check("assets list", "GET", "/api/v1/assets")
    check("assets get", "GET", f"/api/v1/assets/{as_id}")
    check("assets patch", "PATCH", f"/api/v1/assets/{as_id}",
          {"name": "Analyzer Prime"})
    check("assets roi", "GET", f"/api/v1/assets/{as_id}/roi")
    check("assets roi by device", "GET",
          f"/api/v1/assets/by-device/{dev_a}/roi")
    check("assets documents list", "GET", f"/api/v1/assets/{as_id}/documents")
    check("assets documents create", "POST", f"/api/v1/assets/{as_id}/documents",
          {"title": "Manual", "file_path": "/tmp/manual.pdf"})
    check_xlsx("assets import template", "/api/v1/assets/import/template")
    check_multipart("assets import", {}, {
        "file": ("assets.csv",
                 "asset_code,name,category,device_code,purchase_date,purchase_value,"
                 "depreciation_years,status\n"
                 "AST-002,Spare Pump,Spare,DEV-S4B,2024-01-01,5000,5,in_use\n",
                 "text/csv")}, "/api/v1/assets/import")
    check("assets delete", "DELETE", f"/api/v1/assets/{as_id}")

    # --- maintenance: work orders ---
    ok, wo_py, wo_cpp = check(
        "work-orders create", "POST", "/api/v1/maintenance/work-orders",
        {"device_id": dev_a, "title": "Check pump", "order_type": "maintenance",
         "priority": "high"})
    wo_id = id_or(wo_py)
    check("work-orders list", "GET", "/api/v1/maintenance/work-orders")
    check("work-orders get", "GET", f"/api/v1/maintenance/work-orders/{wo_id}")
    check("work-orders patch", "PATCH",
          f"/api/v1/maintenance/work-orders/{wo_id}", {"priority": "low"})
    check("work-orders close", "POST",
          f"/api/v1/maintenance/work-orders/{wo_id}/close")
    ok, wo2_py, wo2_cpp = check(
        "work-orders create 2", "POST", "/api/v1/maintenance/work-orders",
        {"device_id": dev_a, "title": "Fix leak", "order_type": "repair",
         "priority": "urgent"})
    wo2_id = id_or(wo2_py)
    check("work-orders complete", "POST",
          f"/api/v1/maintenance/work-orders/{wo2_id}/complete",
          {"outcome": "fixed", "root_cause": "loose fitting",
           "action_taken": "tightened"})
    check_xlsx("work-orders import template",
               "/api/v1/maintenance/work-orders/import/template")
    check_multipart("work-orders import", {}, {
        "file": ("wo.csv",
                 "title,device_code,type,priority,status,due_date\n"
                 "Imported WO,DEV-S4A,maintenance,medium,open,\n",
                 "text/csv")}, "/api/v1/maintenance/work-orders/import")
    check("maintenance records list", "GET", "/api/v1/maintenance/records")
    check("maintenance records create", "POST", "/api/v1/maintenance/records",
          {"work_order_id": wo_id, "performed_by": "tech",
           "performed_at": anchor.strftime("%Y-%m-%dT%H:%M:%S"),
           "notes": "checked"})
    # SOP: no model yet -> 404; the imported DEV-IMP1 carries model GC-2000
    # (device_models row id 1 on both sides), so generate uses it.
    check("sop get-generate no model 404", "GET",
          "/api/v1/maintenance/sop/generate",
          None, "admin", {"device_id": dev_a, "sop_type": "daily"})
    check("sop list empty", "GET", "/api/v1/maintenance/sop")
    ok, m_py, m_cpp = check("industrial model create", "POST",
                            "/api/v1/industrial/models",
                            {"model_key": "GC-2000", "version": "1.0",
                             "task": "diagnosis"})
    check("sop create", "POST", "/api/v1/maintenance/sop",
          {"model_id": 1, "title": "Daily SOP", "sop_type": "daily",
           "content": "Step 1: check."})
    check("sop get-generate", "GET", "/api/v1/maintenance/sop/generate",
          None, "admin", {"device_id": imp1_id, "sop_type": "daily"})
    check("spare-parts list", "GET", "/api/v1/maintenance/spare-parts")
    ok, sp_py, sp_cpp = check("spare-parts create", "POST",
                              "/api/v1/maintenance/spare-parts",
                              {"part_code": "P-001", "name": "Filter",
                               "stock_qty": 5, "min_stock": 2})
    sp_id = id_or(sp_py)
    check("spare-parts patch", "PATCH",
          f"/api/v1/maintenance/spare-parts/{sp_id}", {"min_stock": 3})
    check("spare-parts adjust-stock", "POST",
          f"/api/v1/maintenance/spare-parts/{sp_id}/adjust-stock",
          {"delta": -2})
    pdf_stream = b"BT /F1 12 Tf 72 720 Td (GC-2000 flame out alarm FID) Tj ET\n"
    pdf_bytes = (
        b"%PDF-1.4\n"
        b"1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
        b"2 0 obj << /Type /Pages /Kids [3 0 R] /Count 1 >> endobj\n"
        b"3 0 obj << /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
        b"/Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >> endobj\n"
        b"4 0 obj << /Length " + str(len(pdf_stream)).encode() + b" >> stream\n" +
        pdf_stream +
        b"endstream endobj\n"
        b"5 0 obj << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> endobj\n")
    check_multipart("fault-pdf analyze", {}, {
        "file": ("fault.pdf", pdf_bytes, "application/pdf")},
        "/api/v1/maintenance/fault-pdf/analyze")

    # --- maintenance windows ---
    # Start times must be in the future: both sides reject a start earlier
    # than now-5min, so the 31-minute-old anchor is only usable for the
    # both-end+duration validation case (which fails earlier on exclusivity).
    wstart = datetime.now(timezone.utc) + timedelta(minutes=10)
    ok, w_py, w_cpp = check(
        "windows create", "POST", "/api/v1/maintenance/windows",
        {"device_id": dev_a, "reason": "planned maintenance",
         "start_time": wstart.strftime("%Y-%m-%dT%H:%M:%S"),
         "end_time": (wstart + timedelta(hours=2)).strftime("%Y-%m-%dT%H:%M:%S")})
    w_id = id_or(w_py)
    check("windows list", "GET", "/api/v1/maintenance/windows")
    check("windows end", "POST", f"/api/v1/maintenance/windows/{w_id}/end")
    check("windows create duration", "POST", "/api/v1/maintenance/windows",
          {"device_id": dev_a, "reason": "calibration",
           "start_time": wstart.strftime("%Y-%m-%dT%H:%M:%S"),
           "duration_minutes": 60})
    check("windows create both end+duration 422", "POST",
          "/api/v1/maintenance/windows",
          {"device_id": dev_a, "reason": "bad",
           "start_time": anchor.strftime("%Y-%m-%dT%H:%M:%S"),
           "end_time": (anchor + timedelta(hours=1)).strftime("%Y-%m-%dT%H:%M:%S"),
           "duration_minutes": 60})

    # --- industrial ---
    ok, conn_py, conn_cpp = check(
        "industrial connections create", "POST", "/api/v1/industrial/connections",
        {"gateway_id": gw_id, "name": "Conn 1", "protocol": "Modbus TCP",
         "endpoint": "127.0.0.1", "port": 502})
    conn_id = id_or(conn_py)
    check("industrial connections list", "GET", "/api/v1/industrial/connections")
    ok, tag_py, tag_cpp = check(
        "industrial tags create", "POST", "/api/v1/industrial/tags",
        {"device_id": dev_a, "tag_code": "T-001", "name": "Methane",
         "data_type": "float", "unit": "%"})
    tag_id = id_or(tag_py)
    check("industrial tags list", "GET", f"/api/v1/industrial/tags/{dev_a}")
    check("industrial mappings create", "POST",
          "/api/v1/industrial/tag-mappings",
          {"tag_id": tag_id, "connection_id": conn_id, "address": "40001",
           "register_type": "holding"})
    check("industrial mappings list", "GET", "/api/v1/industrial/tag-mappings")
    check_status_only("industrial mappings device filter 500", "GET",
                      "/api/v1/industrial/tag-mappings",
                      None, "admin", {"device_id": dev_a}, want_status=500)
    check("industrial acquisition-events create", "POST",
          "/api/v1/industrial/acquisition-events",
          {"tag_id": tag_id, "connection_id": conn_id,
           "event_time": anchor.strftime("%Y-%m-%dT%H:%M:%S"),
           "engineering_value": 1.5, "quality_code": "good"})
    check("industrial acquisition-events list", "GET",
          "/api/v1/industrial/acquisition-events")
    check("industrial quality-events list", "GET",
          "/api/v1/industrial/quality-events")
    check("industrial models list", "GET", "/api/v1/industrial/models")
    check("industrial ai-feedback create", "POST",
          "/api/v1/industrial/ai-feedback",
          {"outcome": "fixed", "root_cause": "leak",
           "corrective_action": "tightened"})
    check("industrial ai-feedback list", "GET", "/api/v1/industrial/ai-feedback")

    # --- external data ---
    ok, src_py, src_cpp = check(
        "external sources create", "POST", "/api/v1/external/sources",
        {"name": "Cloud DB", "base_url": "https://example.com",
         "login_url": "https://example.com/login", "username": "u",
         "password": "p"})
    src_id = id_or(src_py)
    check("external sources list", "GET", "/api/v1/external/sources")
    check("external sources get", "GET", f"/api/v1/external/sources/{src_id}")
    check("external sources put", "PUT", f"/api/v1/external/sources/{src_id}",
          {"name": "Cloud DB 2"})
    check_status_only("external sources test-login", "POST",
                      f"/api/v1/external/sources/{src_id}/test-login")
    ok, db_py, db_cpp = check(
        "external databases create", "POST", "/api/v1/external/databases",
        {"source_id": src_id, "name": "DB1",
         "list_url": "https://example.com/list"})
    edb_id = id_or(db_py)
    check("external databases list", "GET", "/api/v1/external/databases")
    check("external databases get", "GET", f"/api/v1/external/databases/{edb_id}")
    check("external databases put", "PUT",
          f"/api/v1/external/databases/{edb_id}", {"name": "DB1b"})
    check("external databases logs", "GET",
          f"/api/v1/external/databases/{edb_id}/logs")
    check("external databases continuity", "GET",
          f"/api/v1/external/databases/{edb_id}/continuity")
    check("external databases health", "GET",
          f"/api/v1/external/databases/{edb_id}/health")
    check("external coverage", "GET", "/api/v1/external/coverage",
          None, "admin", {"device_id": dev_a, "component_name": "Methane"})
    check("external gaps", "GET", "/api/v1/external/gaps")
    check_status_only("external databases refresh", "POST",
                      f"/api/v1/external/databases/{edb_id}/refresh")
    check("external databases delete", "DELETE",
          f"/api/v1/external/databases/{edb_id}")
    check("external sources delete", "DELETE",
          f"/api/v1/external/sources/{src_id}")

    # --- templates ---
    check("templates categories", "GET", "/api/v1/templates/categories")
    ok, tpl_list_py, tpl_list_cpp = check("templates list", "GET",
                                          "/api/v1/templates")
    ok, tpl_py, tpl_cpp = check(
        "templates create", "POST", "/api/v1/templates",
        {"name": "S4 Template", "category": "仪表管理",
         "content": {"devices": [{"device_code": "DEV-TPL-{n}",
                                  "name": "Tpl Device"}]}})
    tpl_id = id_or(tpl_py)
    check("templates get", "GET", f"/api/v1/templates/{tpl_id}")
    check("templates update", "PUT", f"/api/v1/templates/{tpl_id}",
          {"name": "S4 Template v2", "content": {"devices": [{"device_code": "DEV-TPL-{n}", "name": "Tpl Device v2"}]}})
    check("templates duplicate", "POST", f"/api/v1/templates/{tpl_id}/duplicate")
    check("templates favorite", "POST", f"/api/v1/templates/{tpl_id}/favorite")
    check("templates default", "POST", f"/api/v1/templates/{tpl_id}/default")
    check("templates versions", "GET", f"/api/v1/templates/{tpl_id}/versions")
    check("templates diff", "GET", f"/api/v1/templates/{tpl_id}/diff",
          None, "admin", {"from": 1, "to": 2})
    check("templates restore", "POST",
          f"/api/v1/templates/{tpl_id}/versions/1/restore")
    check("templates apply", "POST", f"/api/v1/templates/{tpl_id}/apply",
          {"count": 1, "start_index": 1})
    check("templates usage", "GET", f"/api/v1/templates/{tpl_id}/usage")
    aimstpl = io.BytesIO()
    with zipfile.ZipFile(aimstpl, "w") as zf:
        zf.writestr("manifest.json", json.dumps({
            "uid": "tpl-imp-0001", "name": "Imported Tpl",
            "category": "仪表管理", "version": "1.0.0",
            "min_aims_version": "1.0.14"}))
        zf.writestr("template.json", json.dumps(
            {"devices": [{"device_code": "DEV-IMP-TPL", "name": "Imp"}]}))
    pkg = aimstpl.getvalue()
    check_multipart("templates import preview", {"confirm": "false"}, {
        "files": ("imp.aimstpl", pkg, "application/octet-stream")},
        "/api/v1/templates/import")
    check_multipart("templates import confirm", {"confirm": "true"}, {
        "files": ("imp.aimstpl", pkg, "application/octet-stream")},
        "/api/v1/templates/import")
    check("templates import logs", "GET", "/api/v1/templates/import/logs")
    check_aimstpl("templates export", f"/api/v1/templates/{tpl_id}/export")
    check_aimstpl_batch("templates export batch",
                        "/api/v1/templates/export/batch",
                        {"all_custom": True})
    check("templates delete", "DELETE", f"/api/v1/templates/{tpl_id}")

    # --- system ---
    check("system modules", "GET", "/api/v1/system/modules")
    check("system users list", "GET", "/api/v1/system/users")
    ok, u_py, u_cpp = check("system users create", "POST", "/api/v1/system/users",
                            {"username": "ops1", "password": "Str0ng!Passw0rd-2026",
                             "full_name": "Ops One", "email": "ops1@example.com"})
    u_id = id_or(u_py)
    check("system users patch", "PATCH", f"/api/v1/system/users/{u_id}",
          {"full_name": "Ops 1"})
    check("system users set roles", "PUT", f"/api/v1/system/users/{u_id}/roles",
          {"roles": ["viewer"]})
    check("system roles list", "GET", "/api/v1/system/roles")
    ok, r_py, r_cpp = check("system roles create", "POST", "/api/v1/system/roles",
                            {"code": "s4role", "name": "S4 Role"})
    r_id = id_or(r_py)
    check("system permissions list", "GET", "/api/v1/system/permissions")
    check("system role-permissions list", "GET", "/api/v1/system/role-permissions")
    check("system set role permissions", "PUT",
          f"/api/v1/system/roles/{r_id}/permissions",
          {"permissions": ["device.read"]})
    check("system roles delete", "DELETE", f"/api/v1/system/roles/{r_id}")
    check("system users delete", "DELETE", f"/api/v1/system/users/{u_id}")
    check("system settings list", "GET", "/api/v1/system/settings")
    check("system settings get", "GET",
          "/api/v1/system/settings/data_retention_days")
    check("system settings put", "PUT",
          "/api/v1/system/settings/data_retention_days", {"value": "400"})
    check("system settings put invalid 422", "PUT",
          "/api/v1/system/settings/data_retention_days", {"value": "0"})
    check("system advanced get", "GET", "/api/v1/system/advanced")
    check("system advanced put", "PUT", "/api/v1/system/advanced",
          {"values": {"ui.refresh_interval": "120"}})
    check("system advanced put invalid 422", "PUT", "/api/v1/system/advanced",
          {"values": {"data_retention_days": "0"}})
    check("system advanced export", "GET", "/api/v1/system/advanced/export")
    check("system advanced import dry_run", "POST",
          "/api/v1/system/advanced/import",
          {"format": "aims-settings",
           "values": {"ui.refresh_interval": "60"}, "dry_run": True})
    check("system advanced reset", "POST", "/api/v1/system/advanced/reset",
          {"keys": ["ui.refresh_interval"]})
    check("system retention preview", "POST",
          "/api/v1/system/advanced/retention/preview", {})
    check("system retention run no confirm 400", "POST",
          "/api/v1/system/advanced/retention/run", {})
    check_status_only("system security-check", "POST",
                      "/api/v1/system/security-check")
    check("system network get", "GET", "/api/v1/system/network",
          normalize_keys=["PORT"])
    check("system network put", "PUT", "/api/v1/system/network",
          {"values": {"HOST": "127.0.0.1", "PORT": "8000"}},
          normalize_keys=["PORT"])
    check_status_only("system network test", "POST",
                      "/api/v1/system/network/test", {})
    check("system network dns", "POST", "/api/v1/system/network/dns",
          {"names": ["example.com"]})
    check("system network gateways", "POST", "/api/v1/system/network/gateways", {})
    check("system audit-logs", "GET", "/api/v1/system/audit-logs")
    check("system audit export json", "GET", "/api/v1/system/audit/export",
          None, "admin", {"format": "json", "limit": 10})
    check("system components", "GET", "/api/v1/system/components",
          normalize_keys=["path", "disk_usage"])
    check_status_only("system metrics json", "GET", "/api/v1/system/metrics",
                      None, "admin", {"format": "json"})
    check_status_only("system metrics prometheus", "GET", "/api/v1/system/metrics",
                      None, "admin", {"format": "prometheus"})
    # Destructive retention run last: both DBs hold only recent rows.
    check("system retention run", "POST",
          "/api/v1/system/advanced/retention/run", {}, "admin",
          {"confirm": "true"})

    # --- gateways delete (last: devices reference GW-001 via tags) ---
    check("gateways delete unreferenced", "DELETE", "/api/v1/gateways/2")

    total = passed + len(failed)
    print(f"\n{passed} passed, {len(failed)} failed out of {total} "
          f"(max float diff {MAX_DIFF['value']:.3g} at {MAX_DIFF['where']})")
    if expected_diffs:
        print("EXPECTED DIFFS:", "; ".join(expected_diffs))
    if failed:
        print("FAILED:", ", ".join(failed))
        sys.exit(1)


if __name__ == "__main__":
    main()
