"""页面功能测试（补丁 1.0.14-p1）：在页面直接运行，不依赖后端测试开关、不需要密码、只发 GET。"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HTML = (ROOT / "frontend.html").read_text(encoding="utf-8")


def _section():
    a = HTML.index("// ===== 系统设置 → 功能测试")
    return HTML[a:HTML.index("// ===== Data Analysis Page", a)]


def test_tab_and_panel_exist():
    assert "switchSysTab('selftest',this)" in HTML and 'id="sys-selftest"' in HTML
    for el in ("stConn", "stStab", "stConcN", "stRoundsN", "stRunBtn", "stBody", "stSummary"):
        assert f'id="{el}"' in HTML, el


def test_read_only_and_default_test_account():
    js = _section()
    # 除了测试账号登录（POST /auth/login）之外，只能发 GET
    assert re.findall(r"method:\s*'(\w+)'", js) == ["POST"]
    assert "apiBase() + '/auth/login'" in js
    # 默认测试账号 admin / admin，可在页面修改
    assert 'id="stUser" value="admin"' in HTML and 'id="stPw" value="admin"' in HTML
    # 测试令牌只在内存里：不写 localStorage，用完清掉
    assert "localStorage.setItem" not in js and "_st.token = null;" in js
    assert "AIMS_TEST_MODE" not in HTML
    for p in ("app/core/config.py", "app/api/deps.py", "app/main.py"):
        assert "AIMS_TEST_MODE" not in (ROOT / p).read_text(encoding="utf-8"), p


def test_endpoints_are_real_get_routes():
    routes = set()
    for p in (ROOT / "app" / "api" / "v1").glob("*.py"):
        t = p.read_text(encoding="utf-8")
        prefixes = {m.group(1): (re.search(r'prefix="([^"]*)"', m.group(2)) or [None, ""])[1]
                    for m in re.finditer(r"(\w+)\s*=\s*APIRouter\(([^)]*)\)", t)}
        for m in re.finditer(r'@(\w+)\.get\("([^"]*)"', t):
            routes.add(prefixes.get(m.group(1), "") + m.group(2))
    eps = re.findall(r"\['[^']+', '([^']+)'\]", _section())
    assert len(eps) >= 30
    missing = [e for e in eps if e.split("?")[0] not in routes]
    assert not missing, missing
