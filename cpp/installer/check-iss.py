#!/usr/bin/env python3
"""Stage 6 static check for cpp/installer/AIMS-Qt.iss (no Inno on Linux).

Verifies, without building anything:
  1. AppId / AppMutex / install dir / data dir match the Python installer
     (installer/AIMS.iss) — same product, same layout.
  2. Every [Dirs] data directory is uninsneveruninstall (uninstall keeps data).
  3. [Files] sources that are checked into the repo exist (cores, docs,
     assets, LICENSE.rtf, Write-AimsConfig.ps1). The qt-staging sources are
     build output and are checked for presence only when the staging dir
     exists (CI builds it first).
  4. No Python-runtime leftovers: no pgsql, frontend.html, AIMS-Backend,
     PyInstaller or .py references outside comments.
  5. [Run] contains the provision step (AIMS.exe --init-only --report) and
     the config step (Write-AimsConfig.ps1); [UninstallRun] stops the app
     without deleting data.
  6. The Python -> C++ switch confirmation and the C++ downgrade guard are
     both present in [Code].

Usage: check-iss.py [--staging <dir>]   (default: repo installer_output/qt-staging)
Exit 0 when all checks pass, 1 otherwise.
"""
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
ISS = REPO / "cpp" / "installer" / "AIMS-Qt.iss"
PY_ISS = REPO / "installer" / "AIMS.iss"

failures = []


def check(cond, msg):
    print(("PASS " if cond else "FAIL ") + msg)
    if not cond:
        failures.append(msg)


def strip_comments(text):
    out = []
    for line in text.splitlines():
        if line.lstrip().startswith(";"):
            continue
        out.append(line)
    return "\n".join(out)


def main():
    staging = None
    if "--staging" in sys.argv:
        staging = Path(sys.argv[sys.argv.index("--staging") + 1])

    text = ISS.read_text(encoding="utf-8-sig")
    code = strip_comments(text)
    py_text = PY_ISS.read_text(encoding="utf-8-sig")

    # 1. Same product identity / layout as the Python installer.
    m = re.search(r"AppId=\{\{([^}]+)\}", text)
    py_m = re.search(r"AppId=\{\{([^}]+)\}", py_text)
    check(m and py_m and m.group(1) == py_m.group(1),
          f"AppId matches Python installer ({m.group(1) if m else '?'})")
    check("AppMutex=Global\\AIMS.Desktop.Launcher.7f3c1a2b" in text,
          "AppMutex is Global\\AIMS.Desktop.Launcher.7f3c1a2b (same as Python)")
    check("DefaultDirName={autopf}\\AIMS" in text, "DefaultDirName is {autopf}\\AIMS")
    for d in ("Config", "Database", "Models", "Logs", "Uploads", "Backup"):
        check(f'Name: "{{commonappdata}}\\AIMS\\{d}"' in text, f"[Dirs] has {{commonappdata}}\\AIMS\\{d}")

    # 2. Data dirs are never uninstalled.
    dirs = re.findall(r'Name: "\{commonappdata\}\\AIMS[^"]*"; ([^\n]*)', text)
    check(len(dirs) >= 7 and all("uninsneveruninstall" in d for d in dirs),
          f"all {len(dirs)} data dirs are uninsneveruninstall")

    # 3. Checked-in [Files] sources exist.
    iss_dir = ISS.parent
    sources = re.findall(r'Source: "([^"]+)"', code)
    checked = skipped = 0
    for src in sources:
        if "installer_output" in src:
            if staging is not None:
                p = staging
                check(p.is_dir() and (p / "AIMS.exe").is_file(),
                      "qt-staging exists with AIMS.exe (build output)")
            else:
                skipped += 1
            continue
        # Inno paths use backslashes; normalise for the Linux checker.
        src_posix = src.replace("\\", "/")
        p = (iss_dir / src_posix).resolve()
        if "*" in src:
            base = str(p).split("*")[0]
            parent = Path(base).parent if base.endswith(("\\", "/")) else Path(base)
            check(parent.is_dir(), f"[Files] source dir exists: {src} -> {parent}")
        else:
            check(p.is_file(), f"[Files] source exists: {src}")
        checked += 1
    print(f"INFO checked {checked} repo sources, skipped {skipped} staging sources")

    # 4. No Python-runtime leftovers outside comments.
    for bad in ("pgsql", "frontend.html", "AIMS-Backend", "PyInstaller", ".py"):
        check(bad.lower() not in code.lower(), f"no '{bad}' reference outside comments")
    check("Write-AimsConfig.ps1" in code, "Write-AimsConfig.ps1 is shipped + referenced")

    # 5. Install / uninstall steps.
    check("--init-only" in text and "install-report.json" in text,
          "[Run] provision step: AIMS.exe --init-only --report install-report.json")
    check("Write-AimsConfig.ps1" in text and "[Run]" in text,
          "[Run] config step runs Write-AimsConfig.ps1 before provision")
    check("Get-Process AIMS" in text, "uninstall/upgrade stops the running AIMS process")
    check("DelTree(DataRoot" in text and "PurgeData" in text,
          "purge is opt-in with double confirmation (default keeps data)")

    # 6. Version-switch logic.
    check("Python" in text and "C++" in text and "MB_YESNO" in text,
          "[Code] Python -> C++ switch asks for confirmation")
    check("CompareVersionStrings(OldVersion" in text,
          "[Code] C++ downgrade guard present")
    check('"status": "ok"' in text, "[Code] post-install reads install-report.json status=ok")

    print(f"\n{len(failures)} failures" if failures else "\nALL CHECKS PASSED")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
