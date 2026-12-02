#!/usr/bin/env python3
"""Stage 6 smoke test: `aims --init-only` (installer provision mode).

Runs the real single-process binary against throwaway databases and checks:
  1. exit code 0 and the install report JSON says status=ok, database_exists.
  2. first-login.txt is written next to the database (dev layout).
  3. Installed layout: when the database lives in <data>/Database/aims.db,
     first-login.txt must land in <data>/Config/first-login.txt (the path the
     Python installer and the Inno shortcut use) — NOT in
     <data>/Database/Config/ (the stage-1 bug fixed in stage 6).
  4. A second --init-only on the same database is idempotent (exit 0).

Usage: smoke_init_only.py <path to aims binary>
Registered as ctest `app_init_only` (see cpp/app/CMakeLists.txt).
"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def run_init(binary, env_file, report):
    env = dict(os.environ)
    env["AIMS_ENV_FILE"] = str(env_file)
    env.pop("AIMS_CPP_PORT", None)
    try:
        proc = subprocess.run(
            [str(binary), "--init-only", "--report", str(report)],
            env=env, capture_output=True, text=True, timeout=100,
        )
        return proc
    except subprocess.TimeoutExpired as e:
        # R13 diagnostic (T2): capture_output=True + a subprocess timeout
        # smaller than ctest's own TIMEOUT 120 means the child is killed
        # before ctest's deadline, but TimeoutExpired's __str__ does not
        # include.stdout/.stderr, so whatever the binary printed before
        # the kill was silently discarded (CI #23: zero output logged for
        # app_init_only). Print what was captured so a future timeout is
        # not another blank page.
        print(f"[smoke_init_only] TIMEOUT after {e.timeout}s running: {e.cmd}",
            file=sys.stderr)
        print(f"[smoke_init_only] captured stdout:\n{e.stdout}", file=sys.stderr)
        print(f"[smoke_init_only] captured stderr:\n{e.stderr}", file=sys.stderr)
        sys.stderr.flush()
        raise


def check_case(binary, tmp, name, db_path, expect_first_login):
    case_dir = Path(tmp) / name
    case_dir.mkdir(parents=True, exist_ok=True)
    db_path.parent.mkdir(parents=True, exist_ok=True)
    env_file = case_dir / "aims.env"
    env_file.write_text(
        "APP_ENV=dev\n"
        f"DATABASE_URL=sqlite:///{db_path}\n"
        "HOST=127.0.0.1\nPORT=18099\nTEST_ADMIN_DEFAULT=true\n",
        encoding="utf-8",
    )
    report = case_dir / "install-report.json"
    proc = run_init(binary, env_file, report)
    assert proc.returncode == 0, f"{name}: exit {proc.returncode}\n{proc.stdout}\n{proc.stderr}"
    data = json.loads(report.read_text(encoding="utf-8"))
    assert data["status"] == "ok", f"{name}: report status {data}"
    assert data["database_exists"] is True, f"{name}: {data}"
    assert data["first_login_exists"] is True, f"{name}: {data}"
    assert Path(data["first_login_file"]) == expect_first_login, (
        f"{name}: first-login path {data['first_login_file']} != {expect_first_login}")
    assert expect_first_login.is_file(), f"{name}: {expect_first_login} missing"
    assert "admin" in expect_first_login.read_text(encoding="utf-8"), (
        f"{name}: first-login.txt has no admin user")
    # Idempotent second run on the same database.
    proc2 = run_init(binary, env_file, report)
    assert proc2.returncode == 0, f"{name} (2nd run): exit {proc2.returncode}"
    print(f"PASS {name}: report ok, first-login at {expect_first_login}")
    return True


def main():
    binary = Path(sys.argv[1])
    assert binary.is_file(), f"aims binary not found: {binary}"
    with tempfile.TemporaryDirectory(prefix="aims-stage6-init-only-") as tmp:
        # Case 1: dev layout — <dir>/aims.db -> <dir>/Config/first-login.txt
        db1 = Path(tmp) / "dev" / "aims.db"
        check_case(binary, tmp, "dev", db1, Path(tmp) / "dev" / "Config" / "first-login.txt")
        # Case 2: installed layout — <data>/Database/aims.db ->
        # <data>/Config/first-login.txt (NOT <data>/Database/Config/).
        db2 = Path(tmp) / "data" / "Database" / "aims.db"
        check_case(binary, tmp, "installed",
                   db2, Path(tmp) / "data" / "Config" / "first-login.txt")
        wrong = Path(tmp) / "data" / "Database" / "Config" / "first-login.txt"
        assert not wrong.exists(), f"installed: first-login.txt leaked to {wrong}"
    print("PASS app_init_only: all cases")
    return 0


if __name__ == "__main__":
    sys.exit(main())
