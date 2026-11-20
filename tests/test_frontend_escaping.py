"""L-06：前端 innerHTML 转义静态扫描的回归测试。

tools/check_frontend_escaping.py 扫描 frontend.html 里所有 .innerHTML
拼接：服务端字段必须经 escHtml/tplEsc 转义、onclick JS 字符串须经
jsSq、onclick 数字参数须经 Number()。本文件只做包装与规则回归：
- 全文件扫描必须零失败（这是本次 L-06 修复的验收条件）；
- 几条最小片段用例，锁住检查器的关键判定（裸值报、转义过、
  三元条件位不报、&& 左操作数不报）。
"""

from __future__ import annotations

from pathlib import Path

from tools.check_frontend_escaping import check_frontend

FRONTEND = Path(__file__).resolve().parents[1] / "frontend.html"


def test_frontend_inner_html_scan_passes():
    problems = check_frontend(FRONTEND)
    assert problems == [], "\n".join(problems)


def _scan_snippet(tmp_path: Path, body: str) -> list[str]:
    p = tmp_path / "snippet.html"
    p.write_text(
        "<html><body><script>\n"
        "function render(rows) {\n"
        "  var box = document.getElementById('x');\n"
        + body
        + "\n}\n</script></body></html>",
        encoding="utf-8",
    )
    return check_frontend(p)


def test_raw_server_field_is_flagged(tmp_path):
    problems = _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<div>' + r.name + '</div>'; }).join('');",
    )
    assert problems, "裸服务端字段插进 innerHTML 应当被报出来"


def test_escaped_server_field_passes(tmp_path):
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<div>' + escHtml(r.name) + '</div>'; }).join('');",
    ) == []


def test_onclick_js_string_context(tmp_path):
    # onclick 里 '...' 是 JS 字符串：裸值必报；jsSq 必须过（白名单）。
    # 已知局限：检查器不区分 HTML 文本语境与 JS 字符串语境，escHtml
    # 在这里也会过——escHtml 的 &#39; 会被浏览器属性解析还原成 '，
    # onclick JS 字符串里须用 jsSq，这条靠人工复核（L-06 修复时已逐处
    # 改过），检查器只负责“裸值必报”这道底线。
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<button onclick=\"go(\\'' + r.id + '\\')\">x</button>'; }).join('');",
    ), "onclick 里用裸值应当被报出来"
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<button onclick=\"go(\\'' + jsSq(r.id) + '\\')\">x</button>'; }).join('');",
    ) == []
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<button onclick=\"go(\\'' + escHtml(r.id) + '\\')\">x</button>'; }).join('');",
    ) == []  # 见上：检查器不区分语境，jsSq 靠人工复核


def test_numeric_onclick_arg_needs_number(tmp_path):
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<button onclick=\"del(' + r.id + ')\">x</button>'; }).join('');",
    ), "onclick 数字参数用裸值应当被报出来"
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { return '<button onclick=\"del(' + Number(r.id) + ')\">x</button>'; }).join('');",
    ) == []


def test_ternary_condition_and_and_left_operand_not_flagged(tmp_path):
    # 三元条件位和 && 左操作数只用真假值，值本身不进 HTML。
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(r) { var c = r.lag == null ? '#999' : '#000'; return '<div style=\"color:' + c + '\">' + escHtml(r.name) + '</div>'; }).join('');",
    ) == []
    assert _scan_snippet(
        tmp_path,
        "  box.innerHTML = rows.map(function(u) { var self = _aimsUser && u.id === _aimsUser.id; return '<tr><td>' + escHtml(u.id) + '</td></tr>'; }).join('');",
    ) == []
