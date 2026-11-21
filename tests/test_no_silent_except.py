"""稳定性回归（补丁 1.0.14-p1）：禁止 `except Exception: pass` 静默吞异常。
必须至少记一条 debug 日志（带 exc_info），否则线上故障无从排查。"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[1]
PAT = re.compile(r"^([ \t]*)except Exception(?:\s+as\s+\w+)?:[^\n]*\n\1[ \t]+pass\b", re.M)


def test_no_silent_broad_except():
    bad = []
    for p in list((ROOT / "app").rglob("*.py")) + [ROOT / "run_standalone.py"] + list((ROOT / "tools").glob("*.py")):
        s = p.read_text(encoding="utf-8", errors="ignore")
        for m in PAT.finditer(s):
            bad.append(f"{p.relative_to(ROOT)}:{s[:m.start()].count(chr(10)) + 1}")
    assert not bad, "静默吞异常：" + ", ".join(bad)
