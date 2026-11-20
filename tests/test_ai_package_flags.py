"""GET /ai/packages 的 installable / bundled 标志。

自 1.0.8 平行包移植（后端部分）。平行包里同文件的其余测试（前端“已内置”状态卡、
构建脚本强制内置引擎）对应的是另一种引擎方案，本版不合，故不在此列。
"""
from __future__ import annotations

from app.services import py_packages


def test_list_packages_marks_everything_installable_outside_the_exe(monkeypatch):
    monkeypatch.setattr(py_packages, "is_frozen", lambda: False)
    pk = py_packages.list_packages()
    assert pk and all(p["installable"] is True and p["bundled"] is False for p in pk)


def test_list_packages_in_frozen_exe_is_bundled_state_not_installable(monkeypatch):
    monkeypatch.setattr(py_packages, "is_frozen", lambda: True)
    monkeypatch.setattr(py_packages, "is_installed", lambda name: (name == "llama_cpp", "0.3.2" if name == "llama_cpp" else None))
    by_import = {}
    for p in py_packages.list_packages():
        assert p["installable"] is False
        by_import.setdefault(p["import_name"], []).append(p)
    assert all(p["bundled"] is True for p in by_import["llama_cpp"])
    assert all(p["bundled"] is False for name, ps in by_import.items() if name != "llama_cpp" for p in ps)


def test_packages_api_exposes_the_flags(client):
    pk = client.get("/api/v1/ai/packages").json()
    assert pk and {"installable", "bundled"} <= set(pk[0])


def test_installing_in_frozen_exe_is_still_refused(client, monkeypatch):
    monkeypatch.setattr(py_packages, "is_frozen", lambda: True)
    r = client.post("/api/v1/ai/packages/llama-cpu/install")
    assert r.status_code == 400


# ------------------------------------------------------------------ M-02
def test_simple_packages_pin_exact_versions():
    # 安全报告 M-02：numpy/sklearn/statsmodels 必须钉死 == 版本，不许开放下限。
    import re

    pinned = {p["id"]: p["pip_args"] for p in py_packages.PACKAGES if "pip_args" in p}
    assert pinned == {
        "numpy": ["numpy==1.26.4"],
        "sklearn": ["scikit-learn==1.5.2"],
        "statsmodels": ["statsmodels==0.14.2"],
    }
    for args in pinned.values():
        for a in args:
            assert ">=" not in a and "~=" not in a and a.count("==") == 1


def test_run_pip_forces_only_binary(monkeypatch):
    # 安全报告 M-02：所有 pip 安装都走 --only-binary=:all:，不编译源码。
    import subprocess

    seen = {}

    def fake_run(cmd, **kwargs):
        seen["cmd"] = cmd
        return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

    monkeypatch.setattr(py_packages.subprocess, "run", fake_run)
    py_packages._run_pip(["numpy==1.26.4"])
    assert "--only-binary=:all:" in seen["cmd"]
    assert seen["cmd"][:5] == [py_packages.sys.executable, "-m", "pip", "install", "--no-cache-dir"]


def test_install_package_records_audit_on_success_and_failure(client, db_session, monkeypatch):
    # 安全报告 M-02③：超管 pip 安装成败都记审计（含版本与来源）。
    from app.models.system import AuditLog

    monkeypatch.setattr(py_packages, "is_frozen", lambda: False)
    monkeypatch.setattr(py_packages, "install_package",
                        lambda pid: {"package_id": pid, "installed": True,
                                     "version": "1.26.4", "log_tail": ""})
    r = client.post("/api/v1/ai/packages/numpy/install")
    assert r.status_code == 200, r.text
    row = db_session.query(AuditLog).filter(AuditLog.action == "PY_PACKAGE_INSTALLED").one_or_none()
    assert row is not None and row.detail.get("version") == "1.26.4"
    assert row.detail.get("source") == "PyPI"

    monkeypatch.setattr(py_packages, "install_package",
                        lambda pid: (_ for _ in ()).throw(
                            py_packages.PackageInstallError("boom")))
    r = client.post("/api/v1/ai/packages/numpy/install")
    assert r.status_code == 400
    row = db_session.query(AuditLog).filter(AuditLog.action == "PY_PACKAGE_INSTALL_FAILED").one_or_none()
    assert row is not None and "boom" in (row.detail.get("error") or "")
