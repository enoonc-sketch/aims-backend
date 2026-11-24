"""前端拆分：frontend_src 存在时，必须能原样拼出 frontend.html，且每个 JS 片段都是独立合法的。"""
import json, os, shutil, subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "frontend_src"
pytestmark = pytest.mark.skipif(not SRC.is_dir(), reason="尚未拆分前端（没有 frontend_src）")


def test_frontend_html_matches_sources():
    man = json.loads((SRC / "manifest.json").read_text(encoding="utf-8"))
    built = b"".join(SRC.joinpath(*p.split("/")).read_bytes() for p in man["parts"])
    assert built == (ROOT / "frontend.html").read_bytes(), "frontend.html 与 frontend_src 不一致：运行 tools/build_frontend.py"


def test_every_part_listed_exists_and_no_orphans():
    man = json.loads((SRC / "manifest.json").read_text(encoding="utf-8"))
    listed = set(man["parts"])
    on_disk = {p.relative_to(SRC).as_posix() for p in SRC.rglob("*") if p.is_file() and p.name != "manifest.json" and p.name != "README.md"}
    assert listed == on_disk, f"manifest 与目录不一致：多出 {on_disk - listed}，缺少 {listed - on_disk}"


@pytest.mark.skipif(shutil.which("node") is None, reason="没有 node，跳过 JS 语法检查")
def test_each_js_part_parses_alone():
    bad = []
    for p in sorted((SRC / "js").glob("*.js")):
        r = subprocess.run(["node", "--check", str(p)], capture_output=True, text=True)
        if r.returncode:
            bad.append(f"{p.name}: {r.stderr.strip().splitlines()[0] if r.stderr else ''}")
    assert not bad, bad
