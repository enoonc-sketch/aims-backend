#!/usr/bin/env python3
"""Route authorization lint (run in CI).

Fails when any non-GET route
  * has no auth guard at all, or
  * only calls require_user() (any logged-in user, incl. viewer)
unless it is on the explicit allow-list below with a reason.
Also prints a full route -> guard table.
"""
import glob, os, re, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "backend", "src")

# (Class::method) -> reason. Keep this list short and reviewed.
ALLOW = {
    "AuthController::login": "public: credential check",
    "AuthController::refresh": "public: refresh-token check",
    "AuthController::logout": "revokes caller's own token",
    "AuthController::changePassword": "self-service",
    "AuthController::updateMe": "self-service",
    "AuthController::reportUiState": "loopback UI snapshot, no data exposed",
    "CommunicationController::gatewayIngest": "gateway X-Gateway-Key auth",
    "TemplatesController::exportBatch": "read-only export via POST body",
}

def routes():
    for h in glob.glob(os.path.join(ROOT, "**", "*.h"), recursive=True):
        t = open(h, encoding="utf-8", errors="ignore").read()
        for m in re.finditer(r'ADD_METHOD_TO\(\s*(\w+)::(\w+),\s*"([^"]+)"\s*,([^)]*)\)', t):
            yield m[1], m[2], m[3], m[4].replace("drogon::", "").strip()

def bodies():
    out = {}
    for f in glob.glob(os.path.join(ROOT, "**", "*.cpp"), recursive=True):
        t = open(f, encoding="utf-8", errors="ignore").read()
        for m in re.finditer(r'void\s+(\w+)::(\w+)\s*\(', t):
            s = t.find("{", m.end()); d = 0; i = s
            while i < len(t):
                if t[i] == "{": d += 1
                elif t[i] == "}":
                    d -= 1
                    if d == 0: break
                i += 1
            out[(m[1], m[2])] = t[s:i]
    return out

# GET routes allowed with login only (no page/permission data exposure).
READ_ALLOW = {
    "AuthController::me", "SystemController::readModules", "SystemController::listRoles",
    "SystemController::listSettings", "SystemController::getSetting",
    "SystemController::getAdvanced", "SystemController::listComponents",
    "CommunicationController::gatewaySyncStatus",
}

def guard(b):
    if "require_page" in b:
        m = re.search(r'require_page\([^,]+,\s*"([^"]+)"', b)
        return "page:" + (m[1] if m else "?")
    p = sorted(set(re.findall(r'require_permission\([^,]+,\s*"([^"]+)"', b)))
    if p: return "perm:" + ",".join(p)
    if "require_superuser" in b: return "superuser"
    if "require_user" in b: return "user"
    if "authenticate_optional" in b or "is_superuser" in b: return "optional"
    return "NONE"

def main():
    B = bodies(); bad = []; rows = []
    for c, fn, path, meth in routes():
        g = guard(B.get((c, fn), ""))
        key = f"{c}::{fn}"
        rows.append((meth, path, g, key))
        if meth != "Get" and g in ("NONE", "user", "optional", ) and key not in ALLOW:
            bad.append((meth, path, g, key))
        if meth != "Get" and g.startswith("page:") and key not in ALLOW:
            bad.append((meth, path, g + " (page read guard on a write route)", key))
        if meth == "Get" and g in ("NONE", "user") and key not in ALLOW and key not in READ_ALLOW:
            bad.append((meth, path, g + " (read route without page/permission guard)", key))
    for r in sorted(rows, key=lambda r: r[1]):
        print(f"{r[0]:7} {r[1]:60} {r[2]:28} {r[3]}")
    print(f"\n{len(rows)} routes checked")
    if bad:
        print("\nERROR: write routes without a permission check:")
        for r in bad: print("  ", *r)
        sys.exit(1)
    print("OK: every route is guarded by a permission, a page, superuser, or is allow-listed")

if __name__ == "__main__":
    main()
