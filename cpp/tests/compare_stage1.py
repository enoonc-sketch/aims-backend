#!/usr/bin/env python3
"""Stage 1 comparison test: same request sequence against the Python backend
and the C++ backend; compares HTTP status + JSON structure after normalizing
volatile fields (tokens, timestamps, ids are expected to match on fresh DBs
because the sequence is identical, but datetimes are normalized anyway).

Usage:
    python3 compare_stage1.py --py http://127.0.0.1:8001 --cpp http://127.0.0.1:18082

Both servers must be running on FRESH databases (seeded admin/admin only).
The viewer user is created beforehand by setup_viewer.py (same SQL on both
DBs) — the script logs in as viewer for the 403 cases.
"""
import argparse
import json
import re
import sys
import urllib.request
import urllib.error

ISO_RE = re.compile(
    r"^\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}:?\d{2})?$"
)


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
                out[k] = "<MS>"  # timing noise, not behaviour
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


def call(base, method, path, body=None, token=None, headers=None):
    url = base + path
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method=method)
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    for k, v in (headers or {}).items():
        req.add_header(k, v)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            raw = resp.read().decode()
            return resp.status, json.loads(raw) if raw else None
    except urllib.error.HTTPError as e:
        raw = e.read().decode()
        try:
            return e.code, json.loads(raw) if raw else None
        except json.JSONDecodeError:
            return e.code, raw
    except Exception as e:  # connection errors etc.
        return 0, {"error": str(e)}


def login(base, username, password):
    status, body = call(base, "POST", "/api/v1/auth/login",
                        {"username": username, "password": password})
    assert status == 200, f"login {username} failed on {base}: {status} {body}"
    return body["access_token"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--py", default="http://127.0.0.1:8001")
    ap.add_argument("--cpp", default="http://127.0.0.1:18082")
    args = ap.parse_args()

    py, cpp = args.py, args.cpp
    admin_py = login(py, "admin", "admin")
    admin_cpp = login(cpp, "admin", "admin")
    viewer_py = login(py, "viewer", "admin")
    viewer_cpp = login(cpp, "viewer", "admin")
    tokens = {"py": {"admin": admin_py, "viewer": viewer_py},
              "cpp": {"admin": admin_cpp, "viewer": viewer_cpp}}

    # (name, method, path, body, user) — body may be a callable taking the
    # side name, for values that differ per run (none needed so far).
    now_iso = "2026-11-24T08:00:00"  # fixed reading time; both sides store wall time
    cases = [
        ("health", "GET", "/health", None, None),
        ("login wrong password", "POST", "/api/v1/auth/login",
         {"username": "admin", "password": "wrong"}, None),
        ("login unknown user", "POST", "/api/v1/auth/login",
         {"username": "nobody", "password": "x"}, None),
        ("me admin", "GET", "/api/v1/auth/me", None, "admin"),
        ("me no token", "GET", "/api/v1/auth/me", None, None),
        ("me viewer", "GET", "/api/v1/auth/me", None, "viewer"),
        ("list devices no token 401", "GET", "/api/v1/devices", None, None),
        ("query measurements no token 401", "GET",
         "/api/v1/measurements?device_id=1", None, None),
        ("chain no token 401", "GET", "/api/v1/alarms/1/chain", None, None),
        ("create device no token 401", "POST", "/api/v1/devices", {}, None),
        ("create device viewer invalid body 403", "POST", "/api/v1/devices", {},
         "viewer"),
        ("ack bad path viewer 403", "POST", "/api/v1/alarms/abc/acknowledge", {},
         "viewer"),
        ("ack bad path admin 422", "POST", "/api/v1/alarms/abc/acknowledge", {},
         "admin"),
        ("ui-state no header", "GET", "/api/v1/auth/ui-state?alarms=1", None, None),
        ("create device", "POST", "/api/v1/devices",
         {"device_code": "DEV-1", "name": "Test Device"}, "admin"),
        ("create device dup", "POST", "/api/v1/devices",
         {"device_code": "DEV-1", "name": "Dup"}, "admin"),
        ("create device 422", "POST", "/api/v1/devices", {"name": "NoCode"}, "admin"),
        ("create device viewer 403", "POST", "/api/v1/devices",
         {"device_code": "DEV-2", "name": "Nope"}, "viewer"),
        ("list devices", "GET", "/api/v1/devices", None, "admin"),
        ("list devices q", "GET", "/api/v1/devices?q=DEV", None, "admin"),
        ("list devices bad limit", "GET", "/api/v1/devices?limit=0", None, "admin"),
        ("get device", "GET", "/api/v1/devices/1", None, "admin"),
        ("get device 404", "GET", "/api/v1/devices/999", None, "admin"),
        ("patch device ip", "PATCH", "/api/v1/devices/1",
         {"ip_address": "127.0.0.1"}, "admin"),
        ("test-connection refused", "POST", "/api/v1/devices/1/test-connection",
         {"port": 1}, "admin"),
        ("test-connection no ip device", "POST", "/api/v1/devices/999/test-connection",
         {}, "admin"),
        ("list components", "GET", "/api/v1/devices/1/components", None, "admin"),
        ("configure component", "POST", "/api/v1/devices/1/components",
         {"component_name": "O2", "unit": "%"}, "admin"),
        ("create rule", "POST", "/api/v1/alarms/rules",
         {"device_id": 1, "component_name": "O2", "high_limit": 50}, "admin"),
        ("create rule 422", "POST", "/api/v1/alarms/rules",
         {"component_name": "O2"}, "admin"),
        ("list rules", "GET", "/api/v1/alarms/rules", None, "admin"),
        ("ingest breach", "POST", "/api/v1/measurements",
         {"device_id": 1, "component_name": "O2", "value": 60,
          "time": now_iso}, "admin"),
        ("ingest 422", "POST", "/api/v1/measurements",
         {"component_name": "O2", "value": 60}, "admin"),
        ("ingest bad device 404", "POST", "/api/v1/measurements",
         {"device_id": 999, "component_name": "O2", "value": 60}, "admin"),
        ("ingest batch", "POST", "/api/v1/measurements/batch",
         {"device_id": 1, "readings": [
             {"device_id": 1, "component_name": "O2", "value": 21,
              "time": "2026-11-24T08:01:00"},
             {"device_id": 1, "component_name": "CO", "value": 5,
              "time": "2026-11-24T08:01:00"}]}, "admin"),
        ("query measurements", "GET", "/api/v1/measurements?device_id=1", None, "admin"),
        ("query measurements 422", "GET", "/api/v1/measurements", None, "admin"),
        ("trend", "GET", "/api/v1/measurements/trend?device_id=1", None, "admin"),
        ("trend components", "GET",
         "/api/v1/measurements/trend?device_id=1&components=O2&components=CO", None, "admin"),
        ("history", "GET",
         "/api/v1/measurements/history?device_id=1&component_name=O2", None, "admin"),
        ("list imports", "GET", "/api/v1/measurements/imports", None, "admin"),
        ("list alarms", "GET", "/api/v1/alarms", None, "admin"),
        ("list alarms status", "GET", "/api/v1/alarms?status=active", None, "admin"),
        ("list alarms bad limit", "GET", "/api/v1/alarms?limit=0", None, "admin"),
        ("alarm stats", "GET", "/api/v1/alarms/stats", None, "admin"),
        ("manual alarm", "POST", "/api/v1/alarms",
         {"device_id": 1, "component_name": "CO", "severity": "info",
          "message": "manual note"}, "admin"),
        ("manual alarm 422", "POST", "/api/v1/alarms",
         {"component_name": "CO"}, "admin"),
        ("manual alarm viewer 403", "POST", "/api/v1/alarms",
         {"device_id": 1, "message": "x"}, "viewer"),
        ("ack alarm", "POST", "/api/v1/alarms/1/acknowledge", {}, "admin"),
        ("ack alarm viewer 403", "POST", "/api/v1/alarms/2/acknowledge", {}, "viewer"),
        ("ack alarm 404", "POST", "/api/v1/alarms/999/acknowledge", {}, "admin"),
        ("diagnose alarm", "POST", "/api/v1/alarms/1/diagnose", None, "admin"),
        ("diagnose alarm 404", "POST", "/api/v1/alarms/999/diagnose", None, "admin"),
        ("chain alarm", "GET", "/api/v1/alarms/1/chain", None, "admin"),
        ("chain alarm 404", "GET", "/api/v1/alarms/999/chain", None, "admin"),
        ("chain bad id 422", "GET", "/api/v1/alarms/abc/chain", None, "admin"),
        ("resolve alarm", "POST", "/api/v1/alarms/1/resolve",
         {"resolution": "fixed"}, "admin"),
        ("create shelf", "POST", "/api/v1/alarms/shelves",
         {"rule_id": 1, "reason": "test"}, "admin"),
        ("create shelf both empty 422", "POST", "/api/v1/alarms/shelves", {}, "admin"),
        ("create shelf rule 404", "POST", "/api/v1/alarms/shelves",
         {"rule_id": 999}, "admin"),
        ("list shelves", "GET", "/api/v1/alarms/shelves", None, "admin"),
        ("create window", "POST", "/api/v1/alarms/maintenance-windows",
         {"device_id": 1, "component_name": "O2",
          "starts_at": "2026-11-24T07:00:00", "ends_at": "2026-11-24T09:00:00",
          "reason": "planned"}, "admin"),
        ("create window bad range 422", "POST", "/api/v1/alarms/maintenance-windows",
         {"device_id": 1, "starts_at": "2026-11-24T09:00:00",
          "ends_at": "2026-11-24T07:00:00"}, "admin"),
        ("create window no target 422", "POST", "/api/v1/alarms/maintenance-windows",
         {"starts_at": "2026-11-24T07:00:00",
          "ends_at": "2026-11-24T09:00:00"}, "admin"),
        ("list windows", "GET", "/api/v1/alarms/maintenance-windows", None, "admin"),
        ("delete shelf", "DELETE", "/api/v1/alarms/shelves/1", None, "admin"),
        ("delete shelf 404", "DELETE", "/api/v1/alarms/shelves/999", None, "admin"),
        ("delete window", "DELETE", "/api/v1/alarms/maintenance-windows/1", None, "admin"),
        ("delete window 404", "DELETE", "/api/v1/alarms/maintenance-windows/999",
         None, "admin"),
        ("delete import 404", "DELETE", "/api/v1/measurements/imports/999", None, "admin"),
        ("refresh", "POST", "/api/v1/auth/refresh", None, None),  # body set below
        ("ui-state alarms", "GET", "/api/v1/auth/ui-state?alarms=1", None, "launcher"),
    ]

    passed, failed = 0, []
    refresh_tokens = {}
    for name, method, path, body, user in cases:
        # Refresh needs the refresh token from the login response; fetch it
        # fresh per side (login again so the token is unused).
        if name == "refresh":
            results = {}
            for side, base in (("py", py), ("cpp", cpp)):
                st, b = call(base, "POST", "/api/v1/auth/login",
                             {"username": "admin", "password": "admin"})
                rt = b["refresh_token"]
                results[side] = call(base, "POST", "/api/v1/auth/refresh",
                                     {"refresh_token": rt})
                # replay must fail
                st2, b2 = call(base, "POST", "/api/v1/auth/refresh",
                               {"refresh_token": rt})
                results[side + "_replay"] = (st2, b2)
            ok = True
            for key in ("py", "cpp"):
                s1, b1 = results[key]
                if s1 != 200:
                    ok = False
            s1p, b1p = results["py"]
            s1c, b1c = results["cpp"]
            ok = ok and s1p == s1c and normalize(b1p) == normalize(b1c)
            ok = ok and results["py_replay"][0] == results["cpp_replay"][0] == 401
            if ok:
                passed += 1
                print(f"PASS {name} (+replay 401)")
            else:
                failed.append(name)
                print(f"FAIL {name}: py={results['py']} cpp={results['cpp']} "
                      f"replay py={results['py_replay'][0]} cpp={results['cpp_replay'][0]}")
            continue

        headers = {}
        if user == "launcher":
            headers = {"X-AIMS-Launcher": "test-launcher-token-123"}
            user = None
        results = {}
        for side, base in (("py", py), ("cpp", cpp)):
            tok = tokens[side].get(user) if user else None
            results[side] = call(base, method, path, body, tok, headers)
        (sp, bp), (sc, bc) = results["py"], results["cpp"]
        nbp, nbc = normalize(bp), normalize(bc)
        if name == "health":
            # Known intentional difference: Python reports the product
            # version, C++ reports the rewrite stage version.
            nbp = {**nbp, "version": "<VER>"} if isinstance(nbp, dict) else nbp
            nbc = {**nbc, "version": "<VER>"} if isinstance(nbc, dict) else nbc
        if sp == sc and nbp == nbc:
            passed += 1
            print(f"PASS {name} [{sp}]")
        else:
            failed.append(name)
            print(f"FAIL {name}: status py={sp} cpp={sc}")
            if nbp != nbc:
                print(f"  py : {json.dumps(nbp, ensure_ascii=False)[:800]}")
                print(f"  cpp: {json.dumps(nbc, ensure_ascii=False)[:800]}")

    print(f"\n{passed} passed, {len(failed)} failed out of {passed + len(failed)}")
    if failed:
        print("FAILED:", ", ".join(failed))
        sys.exit(1)


if __name__ == "__main__":
    main()
