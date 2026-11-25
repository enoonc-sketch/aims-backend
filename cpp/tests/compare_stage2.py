#!/usr/bin/env python3
"""Stage 2 comparison test: same request sequence against the Python backend
and the C++ backend; compares HTTP status + JSON after normalizing volatile
fields (tokens, timestamps, ids are expected to match on fresh DBs because
the sequence is identical, but datetimes are normalized anyway).

Floats are compared with a tolerance, not exact equality. Pure-arithmetic
paths agree to 1e-9. Holt is fitted by statsmodels (brute-force grid +
SLSQP, default ftol 1e-6, which stops early in a flat SSE valley) on the
Python side and by an identical-SSE Nelder-Mead + polish minimisation on
the C++ side, which finds a marginally better optimum; Holt-derived
4dp-rounded engine outputs therefore agree to ~2.5e-4 (measured max 2e-4
on step-change series, ~1e-5 on smooth series), while validation metrics
still agree to 4dp. The script reports the largest float difference seen.

Usage:
    python3 compare_stage2.py --py http://127.0.0.1:8001 --cpp http://127.0.0.1:18082

Both servers must be running on FRESH databases (seeded admin/admin only).
The viewer user is created beforehand by setup_viewer.py (same SQL on both
DBs) — the script logs in as viewer for the 403 cases.

Known, documented divergences (asserted, not failures):
  * model selection on the near-tied linear series: Python Holt RMSE
    0.2390748 vs LinearRegression 0.2390681 (gap 6.7e-6); the C++ Holt
    finds the better optimum and wins the tie. The check normalises
    model_name to <TIED-MODEL> when both sides pick one of the two tied
    candidates and the metrics agree.
  * POST /ai/diagnosis/train with enough history: Python trains a sklearn
  IsolationForest and returns 200; the C++ backend cannot train in-process
  (training stays offline, exported to ONNX) and returns 501.
"""
import argparse
import json
import math
import re
import sys
import urllib.request
import urllib.error
from datetime import datetime, timedelta, timezone

ISO_RE = re.compile(
    r"^\d{4}-\d{2}-\d{2}[T ]\d{2}:\d{2}(:\d{2}(\.\d+)?)?(Z|[+-]\d{2}:?\d{2})?$"
)

FLOAT_TOL = 2e-6
# Holt-derived 4dp-rounded engine outputs (predicted values / bounds /
# validation metrics under a forecasts/validation_metrics path).
HOLT_TOL = 2.5e-4
MAX_DIFF = {"value": 0.0, "where": ""}
TIED_MODELS = {"HoltLinear", "LinearRegression"}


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
        tol = HOLT_TOL if ("predicted_values" in path or
                           "validation_metrics" in path or
                           "forecasts" in path) else FLOAT_TOL
        return d <= tol
    if isinstance(a, dict) and isinstance(b, dict):
        if set(a) != set(b):
            return False
        return all(json_equal(a[k], b[k], path + "." + k) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(
            json_equal(x, y, f"{path}[{i}]") for i, (x, y) in enumerate(zip(a, b)))
    return a == b


def call(base, method, path, body=None, token=None, params=None):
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
        with urllib.request.urlopen(req, timeout=60) as resp:
            raw = resp.read().decode()
            return resp.status, json.loads(raw) if raw else None
    except urllib.error.HTTPError as e:
        raw = e.read().decode()
        try:
            return e.code, json.loads(raw) if raw else None
        except json.JSONDecodeError:
            return e.code, raw
    except Exception as e:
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

    passed, failed, expected_diffs = 0, [], []

    def check(name, method, path, body=None, user="admin", params=None):
        nonlocal passed
        results = {}
        for side, base in (("py", py), ("cpp", cpp)):
            tok = tokens[side].get(user) if user else None
            results[side] = call(base, method, path, body, tok, params)
        (sp, bp), (sc, bc) = results["py"], results["cpp"]
        nbp, nbc = normalize(bp), normalize(bc)
        if name == "health":
            nbp = {**nbp, "version": "<VER>"} if isinstance(nbp, dict) else nbp
            nbc = {**nbc, "version": "<VER>"} if isinstance(nbc, dict) else nbc
        if name.startswith("predict linear") and isinstance(nbp, dict) \
                and isinstance(nbc, dict):
            mp, mc = nbp.get("model_name"), nbc.get("model_name")
            if mp in TIED_MODELS and mc in TIED_MODELS and mp != mc:
                nbp["model_name"] = nbc["model_name"] = "<TIED-MODEL>"
                expected_diffs.append(
                    f"{name}: model tie (py {mp} / cpp {mc})")
        if sp == sc and json_equal(nbp, nbc):
            passed += 1
            print(f"PASS {name} [{sp}]")
            return True
        failed.append(name)
        print(f"FAIL {name}: status py={sp} cpp={sc}")
        if nbp != nbc:
            print(f"  py : {json.dumps(nbp, ensure_ascii=False)[:1000]}")
            print(f"  cpp: {json.dumps(nbc, ensure_ascii=False)[:1000]}")
        return False

    # --- setup: devices + deterministic measurement series ---
    # Anchor 31 minutes ago, 60s steps, so both servers' 7-day windows and
    # inferred 60s interval agree. Values: the golden linear series.
    anchor = datetime.now(timezone.utc) - timedelta(minutes=31)
    lin = [20.0 + 0.5 * i + (0.3 if i % 3 == 0 else -0.2) for i in range(30)]

    def ingest(base, token, device_code, component, values, start_offset_min=31):
        st, b = call(base, "POST", "/api/v1/devices",
                     {"device_code": device_code, "name": device_code}, token)
        assert st in (200, 201), f"create {device_code} on {base}: {st} {b}"
        dev_id = b["id"]
        # One shared anchor for BOTH servers: the engine resamples onto
        # midnight-aligned bins (int(interval) seconds), so even a 1s
        # wall-clock difference between the two ingest loops can push the
        # last point across a bin edge and change the resampled series
        # (11 vs 12 points, different fits). Identical timestamps keep the
        # comparison apples-to-apples.
        t0 = anchor
        for i, v in enumerate(values):
            t = (t0 + timedelta(seconds=60 * i)).strftime("%Y-%m-%dT%H:%M:%S")
            st, b = call(base, "POST", "/api/v1/measurements",
                         {"device_id": dev_id, "component_name": component,
                          "value": v, "time": t}, token)
            assert st == 201, f"ingest {device_code}#{i} on {base}: {st} {b}"
        return dev_id

    devs = {}
    for side, base in (("py", py), ("cpp", cpp)):
        tok = tokens[side]["admin"]
        devs[side] = {}
        devs[side]["lin"] = ingest(base, tok, "DEV-LIN", "O2", lin)
        devs[side]["frozen"] = ingest(base, tok, "DEV-FROZEN", "O2", [42.0] * 30)
        devs[side]["few"] = ingest(base, tok, "DEV-FEW", "O2", [1.0, 2.0, 1.5, 1.8])
        st, b = call(base, "POST", "/api/v1/devices",
                     {"device_code": "DEV-EMPTY", "name": "DEV-EMPTY"}, tok)
        assert st in (200, 201), f"create DEV-EMPTY on {base}: {st} {b}"
        devs[side]["empty"] = b["id"]
    assert devs["py"] == devs["cpp"], f"device ids diverged: {devs}"

    lin_id = devs["py"]["lin"]
    frozen_id = devs["py"]["frozen"]
    few_id = devs["py"]["few"]
    empty_id = devs["py"]["empty"]

    # --- predict ---
    check("health", "GET", "/health", None, None)
    check("predict no token 401", "POST", "/api/v1/ai/predict",
          {"device_id": lin_id, "component_name": "O2"}, None)
    check("predict viewer 403", "POST", "/api/v1/ai/predict",
          {"device_id": lin_id, "component_name": "O2"}, "viewer")
    check("predict device 404", "POST", "/api/v1/ai/predict",
          {"device_id": 999, "component_name": "O2"})
    check("predict 422 missing component", "POST", "/api/v1/ai/predict",
          {"device_id": lin_id})
    check("predict 422 bad horizon", "POST", "/api/v1/ai/predict",
          {"device_id": lin_id, "component_name": "O2", "horizon_hours": "x"})
    check("predict linear 24h", "POST", "/api/v1/ai/predict",
          {"device_id": lin_id, "component_name": "O2", "horizon_hours": 24})
    check("predict linear 6h", "POST", "/api/v1/ai/predict",
          {"device_id": lin_id, "component_name": "O2", "horizon_hours": 6})
    check("predict frozen hard reject", "POST", "/api/v1/ai/predict",
          {"device_id": frozen_id, "component_name": "O2", "horizon_hours": 24})
    check("predict few points degraded", "POST", "/api/v1/ai/predict",
          {"device_id": few_id, "component_name": "O2", "horizon_hours": 24})
    check("predict no data degraded", "POST", "/api/v1/ai/predict",
          {"device_id": empty_id, "component_name": "O2", "horizon_hours": 24})

    # --- health ---
    check("health device 404", "GET", "/api/v1/ai/health/999", None, "admin")
    check("health linear device", "GET", f"/api/v1/ai/health/{lin_id}", None, "admin")
    check("health frozen device", "GET", f"/api/v1/ai/health/{frozen_id}", None, "admin")
    check("health no token 401", "GET", f"/api/v1/ai/health/{lin_id}", None, None)

    # --- diagnose ---
    check("diagnose device 404", "POST", "/api/v1/ai/diagnose",
          {"device_id": 999, "component_name": "O2"})
    check("diagnose 422 missing component", "POST", "/api/v1/ai/diagnose",
          {"device_id": lin_id})
    check("diagnose ok", "POST", "/api/v1/ai/diagnose",
          {"device_id": lin_id, "component_name": "O2"})
    check("diagnose alarm 404", "POST", "/api/v1/ai/diagnose",
          {"device_id": lin_id, "component_name": "O2", "alarm_id": 999})

    # --- diagnosis/train: validation parity; training itself is offline ---
    check("train device 404", "POST", "/api/v1/ai/diagnosis/train", None, "admin",
          {"device_id": 999, "component_name": "O2"})
    check("train few points 422", "POST", "/api/v1/ai/diagnosis/train", None, "admin",
          {"device_id": few_id, "component_name": "O2"})
    check("train missing component 422", "POST", "/api/v1/ai/diagnosis/train", None,
          "admin", {"device_id": lin_id})
    # Enough history: Python trains (200), C++ reports the offline handoff (501).
    results = {}
    for side, base in (("py", py), ("cpp", cpp)):
        results[side] = call(base, "POST", "/api/v1/ai/diagnosis/train", None,
                             tokens[side]["admin"],
                             {"device_id": lin_id, "component_name": "O2"})
    (sp, bp), (sc, bc) = results["py"], results["cpp"]
    if sp == 200 and sc == 501 and bp.get("trained_on") == 30:
        passed += 1
        expected_diffs.append("train enough history (py 200 trained_on=30, cpp 501 offline)")
        print(f"PASS train enough history [expected diff: py 200 / cpp 501]")
    else:
        failed.append("train enough history")
        print(f"FAIL train enough history: py={results['py']} cpp={results['cpp']}")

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
