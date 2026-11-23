# -*- coding: utf-8 -*-
"""AIMS 打包前门禁。任何一项失败 -> 退出码 1 -> BUILD.bat 不允许继续打包。

  1. 全部 .py 能编译（挡住 `from __future__` 前多一行 import 这类事故）
  2. build_exe.spec 里列出的 app.* hiddenimports 对应的文件真实存在
  3. 在临时 SQLite 上跑一次 init_db，确认关键表都建出来（EXE 启动时就是这么建表的）
  4. 核心测试组通过

用法：python tools\\preflight.py [--no-tests]
"""
import ast, os, re, sys, tempfile, subprocess, importlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT); sys.path.insert(0, ROOT)
problems = []

def step(n, msg): print(f"[{n}] {msg}", flush=True)
def fail(msg): problems.append(msg); print("   FAIL:", msg, flush=True)

# 1 ---------------------------------------------------------------- 编译
step(1, "编译全部 .py")
skip = {'.venv', 'venv', 'build', 'dist', '__pycache__', '.git', 'node_modules'}
n = 0
for d, dirs, fs in os.walk(ROOT):
    dirs[:] = [x for x in dirs if x not in skip]
    for f in fs:
        if f.endswith('.py'):
            p = os.path.join(d, f); n += 1
            try:
                compile(open(p, 'rb').read(), p, 'exec')
            except SyntaxError as e:
                fail(f"{os.path.relpath(p, ROOT)} 第 {e.lineno} 行：{e.msg}")
print(f"   已检查 {n} 个文件")

# 1b --------------------------------------------------------------- 前端源码与成品同步
if os.path.isdir(os.path.join(ROOT, "frontend_src")):
    step("1b", "frontend.html 必须与 frontend_src 一致")
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "build_frontend.py"), "--check"])
    if r.returncode != 0:
        fail("frontend.html 与 frontend_src 不一致（见上方提示）")

# 2 ---------------------------------------------------------------- spec 里的 app.* 模块
step(2, "build_exe.spec 的 app.* hiddenimports 必须存在")
spec = os.path.join(ROOT, 'build_exe.spec')
if not os.path.exists(spec):
    fail("缺少 build_exe.spec")
else:
    mods = set(re.findall(r"['\"](app(?:\.[A-Za-z0-9_]+)+)['\"]", open(spec, encoding='utf-8', errors='replace').read()))
    for m in sorted(mods):
        base = os.path.join(ROOT, *m.split('.'))
        if not (os.path.exists(base + '.py') or os.path.isdir(base)):
            fail(f"spec 引用了不存在的模块 {m}")
    print(f"   已核对 {len(mods)} 个模块")
for must in ('frontend.html', 'run_standalone.py', 'cores/vendor/xlsx.full.min.js', 'assets/aims.ico'):
    if not os.path.exists(os.path.join(ROOT, *must.split('/'))):
        fail(f"缺少文件 {must}")

# 3 ---------------------------------------------------------------- init_db 真跑一次
step(3, "临时 SQLite 上执行 init_db，核对关键表")
if not problems:
    tmp = tempfile.mkdtemp(prefix="aims_pf_")
    db = os.path.join(tmp, "pf.db").replace("\\", "/")
    os.environ["DATABASE_URL"] = f"sqlite:///{db}"
    os.environ["AUTO_INIT_DB"] = "true"
    try:
        from app.core.config import reload_settings
        import app.core.config as cm
        cm.settings = reload_settings()
        importlib.import_module("app.db.init_db").init_db(seed=True)
        import sqlite3
        names = {r[0] for r in sqlite3.connect(db).execute("select name from sqlite_master where type='table'")}
        need = {'external_databases', 'system_settings', 'measurement_imports', 'audit_logs', 'device_components', 'devices', 'users'}
        miss = sorted(need - names)
        if miss: fail(f"init_db 后缺表：{miss}")
        print(f"   建出 {len(names)} 张表")
    except Exception as e:
        fail(f"init_db 执行失败：{type(e).__name__}: {e}")
else:
    print("   (前面已有失败，跳过)")

# 4 ---------------------------------------------------------------- 核心测试
if "--no-tests" in sys.argv:
    step(4, "跳过测试（--no-tests）")
elif problems:
    step(4, "跳过测试（前面已有失败）")
else:
    step(4, "核心测试组")
    core = ["tests/test_module_imports.py", "tests/test_migrations_fresh_db.py", "tests/test_restore.py",
            "tests/test_run_standalone_diagnostics.py", "tests/test_frontend_gating.py",
            "tests/test_desktop_window.py", "tests/test_release_chain.py", "tests/test_deploy_dependencies.py"]
    core = [t for t in core if os.path.exists(t)]
    r = subprocess.run([sys.executable, "-m", "pytest", "-q", "-x", "-p", "no:cacheprovider", *core])
    if r.returncode != 0:
        fail("核心测试未通过（见上方 pytest 输出）；若提示 No module named pytest，请先 pip install pytest pytest-asyncio alembic")

print()
if problems:
    print(f"门禁未通过：{len(problems)} 项问题。不要打包。")
    for p in problems: print("  -", p)
    sys.exit(1)
print("门禁通过，可以打包。")
