"""安装 / 卸载基本功能（补丁 1.0.14-p1）：安装前检查、卸载预览、删除数据前的最终备份。"""
import json
from pathlib import Path

import pytest

from app.deploy import cli, precheck
from app.deploy.paths import Layout


@pytest.fixture
def layout(tmp_path, monkeypatch):
    root, data = tmp_path / "prog", tmp_path / "data"
    root.mkdir()
    data.mkdir()
    monkeypatch.setenv("AIMS_DATA_ROOT", str(data))
    return Layout(root)


def test_precheck_fresh_install_ok(layout, monkeypatch):
    monkeypatch.setattr(precheck, "_port_state", lambda port: "free")
    r = precheck.run(layout, api_port=8123)
    names = {c["name"]: c for c in r["checks"]}
    assert names["安装类型"]["detail"].startswith("全新安装")
    assert names["应用端口"]["status"] == "ok"
    assert names["数据目录权限"]["status"] == "ok"
    assert names["内置模型引擎"]["status"] == "warn"      # 没内置：提示，不阻断
    assert "安装前检查" in precheck.report_text(r)


def test_precheck_blocks_port_taken_by_other(layout, monkeypatch):
    monkeypatch.setattr(precheck, "_port_state", lambda port: "other")
    r = precheck.run(layout)
    assert r["ok"] is False and "应用端口" in r["failed"]


def test_precheck_blocks_downgrade(layout, monkeypatch):
    from app.deploy import state as st
    monkeypatch.setattr(precheck, "_port_state", lambda port: "free")
    monkeypatch.setattr(st, "read_state", lambda lay: {"app_version": "99.0.0"})
    r = precheck.run(layout)
    assert "安装类型" in r["failed"]


def test_precheck_low_disk(layout, monkeypatch):
    monkeypatch.setattr(precheck, "_port_state", lambda port: "free")
    monkeypatch.setattr(precheck, "_free_gb", lambda p: 1.0)
    assert "程序盘剩余空间" in precheck.run(layout)["failed"]


@pytest.mark.parametrize("a,b,exp", [("1.0.14", "1.0.14", 0), ("1.0.9", "1.0.14", -1), ("2.0", "1.9.9", 1),
                                     ("1.0.14-p1", "1.0.14", 0)])
def test_version_compare(a, b, exp):
    assert precheck._vcmp(a, b) == exp


def test_uninstall_dry_run_changes_nothing(layout, capsys):
    (layout.backups_dir).mkdir(parents=True)
    (layout.backups_dir / "x.dump").write_bytes(b"1234")
    rc = cli.cmd_uninstall(_ns(layout, dry_run=True, purge=True, json=True))
    assert rc == 0
    plan = json.loads(capsys.readouterr().out)
    assert plan["purge"] is True and plan["data_size_bytes"] >= 4 and plan["final_backup_dir"]
    assert (layout.backups_dir / "x.dump").exists()


def _ns(layout, **kw):
    import argparse
    base = dict(root=str(layout.root), purge=False, yes=False, dry_run=False, json=False,
                final_backup_dir=None, no_final_backup=False, force=False)
    base.update(kw)
    return argparse.Namespace(**base)


class _PG:
    def __init__(self, ready=True):
        self.ready = ready
        self.service = "AIMSPostgreSQL"

    def is_ready(self, timeout=None):
        return self.ready

    def stop(self):
        pass


def _purge_setup(layout, monkeypatch, *, ready=True, backup_ok=True):
    for d in (layout.pg_data, layout.backups_dir, layout.logs_dir):
        d.mkdir(parents=True, exist_ok=True)
        (d / "f").write_text("x")
    monkeypatch.setattr(cli, "_pg", lambda lay: _PG(ready))
    monkeypatch.setattr(cli, "_superuser_password", lambda lay: "pw")
    monkeypatch.setattr(cli, "IS_WINDOWS", False)

    def fake_backup(pg, *, password, reason, safety, layout):
        if not backup_ok:
            raise RuntimeError("dump failed")
        p = layout.backups_dir / "aims-safety-1.dump"
        p.write_bytes(b"DUMP")
        (layout.backups_dir / ("aims-safety-1.dump" + cli.backup.META_SUFFIX)).write_text("{}")
        return {"file": p.name}
    monkeypatch.setattr(cli.backup, "create_backup", fake_backup)


def test_purge_keeps_final_backup_outside_data_dir(layout, monkeypatch, tmp_path):
    _purge_setup(layout, monkeypatch)
    dest = tmp_path / "outside"
    rc = cli.cmd_uninstall(_ns(layout, purge=True, yes=True, final_backup_dir=str(dest)))
    assert rc == 0
    assert (dest / "aims-safety-1.dump").read_bytes() == b"DUMP", "最终备份必须在被删目录之外"
    assert not layout.pg_data.exists() and not layout.backups_dir.exists()


def test_purge_aborts_when_backup_fails(layout, monkeypatch, tmp_path):
    _purge_setup(layout, monkeypatch, backup_ok=False)
    rc = cli.cmd_uninstall(_ns(layout, purge=True, yes=True, final_backup_dir=str(tmp_path / "o")))
    assert rc == cli.EXIT_DB
    assert (layout.pg_data / "f").exists(), "备份失败时数据必须完好"


def test_purge_aborts_when_db_not_running(layout, monkeypatch, tmp_path):
    _purge_setup(layout, monkeypatch, ready=False)
    assert cli.cmd_uninstall(_ns(layout, purge=True, yes=True, final_backup_dir=str(tmp_path / "o"))) == cli.EXIT_DB
    assert (layout.pg_data / "f").exists()


def test_purge_rejects_backup_dir_inside_data(layout, monkeypatch):
    _purge_setup(layout, monkeypatch)
    rc = cli.cmd_uninstall(_ns(layout, purge=True, yes=True, final_backup_dir=str(layout.base / "Backup2")))
    assert rc == cli.EXIT_DB and (layout.pg_data / "f").exists()


def test_purge_force_and_no_backup(layout, monkeypatch, tmp_path):
    _purge_setup(layout, monkeypatch, backup_ok=False)
    assert cli.cmd_uninstall(_ns(layout, purge=True, yes=True, force=True, final_backup_dir=str(tmp_path / "o"))) == 0
    assert not layout.pg_data.exists()
    _purge_setup(layout, monkeypatch)
    assert cli.cmd_uninstall(_ns(layout, purge=True, yes=True, no_final_backup=True)) == 0


def test_purge_without_yes_is_refused(layout, monkeypatch):
    _purge_setup(layout, monkeypatch)
    assert cli.cmd_uninstall(_ns(layout, purge=True)) == cli.EXIT_USAGE
    assert (layout.pg_data / "f").exists()


def test_parser_has_new_commands():
    p = cli.build_parser()
    assert p.parse_args(["precheck"]).func is cli.cmd_precheck
    assert p.parse_args(["engine", "install-bundled"]).func is cli.cmd_engine
    a = p.parse_args(["uninstall", "--dry-run", "--purge", "--final-backup-dir", "X", "--force"])
    assert a.dry_run and a.purge and a.final_backup_dir == "X" and a.force


def test_iss_wires_precheck_engine_and_safe_purge():
    iss = (Path(__file__).resolve().parents[1] / "installer" / "AIMS.iss").read_text(encoding="utf-8-sig")
    assert " precheck --api-port" in iss and "engine install-bundled" in iss
    assert "if PurgeData and (Code <> 0) then" in iss, "最终备份失败时不能再 DelTree"
    assert 'vendor\\engines\\bundled' in iss and "skipifsourcedoesntexist" in iss
