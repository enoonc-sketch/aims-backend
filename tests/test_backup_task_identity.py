"""备份计划任务的运行身份（安全报告 L-12）：NetworkService + 无最高权限。"""
from pathlib import Path

from app.deploy import provision as prov_mod
from app.deploy.paths import Layout


def test_backup_task_runs_as_network_service_without_highest():
    text = (Path(__file__).resolve().parent.parent / "tools" / "Register-AimsTasks.ps1").read_text(encoding="utf-8-sig")
    assert "NT AUTHORITY\\NetworkService" in text
    assert "'/RU', 'SYSTEM'" not in text
    assert "'/RL'" not in text  # 不再传 /RL HIGHEST（省略即 LIMITED）


def test_grant_service_acl_gives_network_service_read_on_config(tmp_path, monkeypatch):
    layout = Layout(root=tmp_path / "app")
    for d in (layout.pg_data, layout.backups_dir, layout.logs_dir, layout.data_dir, layout.config_dir):
        d.mkdir(parents=True, exist_ok=True)
    calls = []

    def fake_run(argv, **kwargs):
        calls.append(argv)
        return type("R", (), {"returncode": 0})()

    monkeypatch.setattr(prov_mod, "IS_WINDOWS", True)
    monkeypatch.setattr(prov_mod.subprocess, "run", fake_run)
    prov_mod._grant_service_acl(layout)
    config_calls = [c for c in calls if str(layout.config_dir) in c]
    assert len(config_calls) == 1, config_calls
    assert "*S-1-5-20:(OI)(CI)R" in config_calls[0]
    # Config 只给读；数据目录仍给完全控制
    assert any("*S-1-5-20:(OI)(CI)F" in c for c in calls)
