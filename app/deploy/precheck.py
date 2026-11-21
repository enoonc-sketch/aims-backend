"""安装前环境检查（补丁 1.0.14-p1）：`AIMS-Backend.exe deploy precheck`。

与 doctor 的分工：doctor 检查"装好的系统能不能用"，precheck 检查"这台机器能不能装/修复"，
只读、秒级完成、不需要数据库。安装程序在复制文件后、provision 之前调用它，
有 fail 项就停下并把原因显示给用户，不再等 provision 跑一半才报错。
"""
from __future__ import annotations

import os
import platform
import shutil
import socket
import sys
from pathlib import Path
from typing import Any

from app.deploy import APP_VERSION
from app.deploy import state as state_mod

OK, WARN, FAIL = "ok", "warn", "fail"
MIN_FREE_GB = 3.0          # 程序约 1–3 GB + 首次备份
WARN_FREE_GB = 6.0


def _item(name: str, status: str, detail: str, fix: str = "") -> dict[str, str]:
    return {"name": name, "status": status, "detail": detail, "fix": fix}


def _free_gb(path: Path) -> float:
    p = path
    while not p.exists() and p != p.parent:
        p = p.parent
    try:
        return round(shutil.disk_usage(p).free / 1024 ** 3, 1)
    except OSError:
        return -1.0


def _port_state(port: int) -> str:
    """free / aims（被 AIMS 自己占用）/ other"""
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(0.3)
    try:
        if s.connect_ex(("127.0.0.1", port)) != 0:
            return "free"
    finally:
        s.close()
    try:
        import urllib.request
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with opener.open(f"http://127.0.0.1:{port}/health", timeout=1.0) as r:
            return "aims" if r.status == 200 else "other"
    except Exception:  # noqa: BLE001
        return "other"


def _vcmp(a: str, b: str) -> int:
    def parts(v):
        out = []
        for seg in str(v or "0").split("."):
            digits = "".join(ch for ch in seg if ch.isdigit())
            out.append(int(digits or 0))
        return out
    pa, pb = parts(a), parts(b)
    n = max(len(pa), len(pb))
    pa += [0] * (n - len(pa))
    pb += [0] * (n - len(pb))
    return (pa > pb) - (pa < pb)


def run(layout, *, api_port: int = 8000) -> dict[str, Any]:
    checks: list[dict[str, str]] = []

    # 操作系统
    if sys.platform == "win32":
        ver = platform.version()
        build = int(ver.split(".")[-1]) if ver.split(".")[-1].isdigit() else 0
        bits64 = platform.machine().lower() in ("amd64", "x86_64", "arm64")
        st = OK if bits64 and build >= 17763 else FAIL
        checks.append(_item("操作系统", st, f"Windows {platform.release()}（build {build}，{platform.machine()}）",
                            "" if st == OK else "需要 64 位 Windows 10 1809（build 17763）及以上或 Windows 11"))
    else:
        checks.append(_item("操作系统", WARN, f"{platform.system()} {platform.release()}",
                            "安装包只支持 Windows；其他系统请用源码 / Docker 部署"))

    # 磁盘
    for label, path in (("程序盘剩余空间", layout.root), ("数据盘剩余空间", layout.data_dir)):
        gb = _free_gb(path)
        st = OK if gb < 0 or gb >= WARN_FREE_GB else (WARN if gb >= MIN_FREE_GB else FAIL)
        checks.append(_item(label, st, "无法检测" if gb < 0 else f"{gb} GB（{path}）",
                            "" if st == OK else f"至少需要 {MIN_FREE_GB} GB，建议 {WARN_FREE_GB} GB 以上（含备份）"))

    # 数据目录可写
    target = layout.data_dir
    probe_dir = target if target.exists() else target.parent
    try:
        probe_dir.mkdir(parents=True, exist_ok=True)
        probe = probe_dir / ".aims-precheck"
        probe.write_text("ok", encoding="utf-8")
        probe.unlink()
        checks.append(_item("数据目录权限", OK, f"{target} 可写"))
    except OSError as exc:
        checks.append(_item("数据目录权限", FAIL, f"{target} 不可写：{exc}",
                            "以管理员身份运行安装程序，或检查安全软件是否拦截"))

    # 端口
    st = _port_state(api_port)
    checks.append(_item("应用端口", OK if st in ("free", "aims") else FAIL,
                        {"free": f"{api_port} 空闲", "aims": f"{api_port} 正被 AIMS 使用（覆盖安装时会先停止）",
                         "other": f"{api_port} 被其他程序占用"}[st],
                        "" if st != "other" else "关闭占用该端口的程序，或安装时改用其他端口（-ApiPort）"))

    # 版本（防降级）
    state = state_mod.read_state(layout)
    installed = state.get("app_version")
    if not installed:
        checks.append(_item("安装类型", OK, f"全新安装 {APP_VERSION}"))
    else:
        c = _vcmp(installed, APP_VERSION)
        if c > 0:
            checks.append(_item("安装类型", FAIL, f"已安装 {installed}，比本安装包 {APP_VERSION} 新",
                                "请使用不低于已安装版本的安装包；确需回退请先备份并联系技术支持"))
        else:
            checks.append(_item("安装类型", OK, ("修复安装 " if c == 0 else "覆盖升级 ")
                                + f"{installed} → {APP_VERSION}（数据保留）"))

    # 内置模型引擎（补丁 1.0.14-p1）
    try:
        from app.services import engine_installer as ei
        b = ei.bundled_engine_info(layout.root)
    except Exception as exc:  # noqa: BLE001
        b, err = None, str(exc)
    else:
        err = ""
    if b:
        checks.append(_item("内置模型引擎", OK if b.get("hash_ok") else FAIL,
                            f"{b['id']} {b.get('tag') or ''}" + ("，校验通过" if b.get("hash_ok") else "，文件校验不一致"),
                            "" if b.get("hash_ok") else "安装包可能损坏，请重新下载安装包"))
    else:
        checks.append(_item("内置模型引擎", WARN, "安装包未内置" + (f"（{err}）" if err else ""),
                            "装好后可在 AI 中心 → 模型下载 在线安装，或用带 -BundleEngine 构建的安装包"))

    failed = [c for c in checks if c["status"] == FAIL]
    return {"ok": not failed, "version": APP_VERSION, "checks": checks,
            "failed": [c["name"] for c in failed]}


def report_text(result: dict[str, Any]) -> str:
    mark = {OK: "[ OK ]", WARN: "[WARN]", FAIL: "[FAIL]"}
    lines = [f"AIMS {result['version']} 安装前检查：" + ("通过" if result["ok"] else "未通过")]
    for c in result["checks"]:
        lines.append(f"  {mark[c['status']]} {c['name']}：{c['detail']}")
        if c["fix"] and c["status"] != OK:
            lines.append(f"         → {c['fix']}")
    return "\n".join(lines)
