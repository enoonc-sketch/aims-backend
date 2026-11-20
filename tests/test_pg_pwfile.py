"""initdb 的 pw.txt 权限（安全报告 L-04）：口令文件必须 0600 且用后删除。"""
import os
import stat
from pathlib import Path

import pytest

from app.deploy import pg as pg_mod
from app.deploy.paths import Layout


def test_initdb_pwfile_is_0600_and_removed(tmp_path, monkeypatch):
    layout = Layout(root=tmp_path / "app")
    pg = pg_mod.Postgres(layout)
    pw_dir = tmp_path / "pwdir"
    pw_dir.mkdir()
    monkeypatch.setattr(pg_mod.tempfile, "mkdtemp", lambda prefix=None: str(pw_dir))
    monkeypatch.setattr(pg_mod.Postgres, "has_binaries", lambda self: True)
    monkeypatch.setattr(pg_mod.Postgres, "initialized", property(lambda self: False))
    monkeypatch.setattr(pg_mod.Postgres, "configure", lambda self, **kw: None)

    seen = {}

    def fake_run(self, args, timeout=None):
        seen["pwfile"] = next(str(a) for a in args if str(a).startswith("--pwfile=")).split("=", 1)[1]
        # initdb 还没跑完时口令文件必须已经是 0600
        mode = stat.S_IMODE(os.stat(seen["pwfile"]).st_mode)
        assert mode == 0o600, oct(mode)
        return pg_mod.PgResult(args=args, code=0, stdout="", stderr="")

    monkeypatch.setattr(pg_mod.Postgres, "run", fake_run)
    pg.initdb("super-secret-pw-123")
    # finally 里删掉整个临时目录，口令不留盘
    assert not pw_dir.exists()
    assert seen["pwfile"].endswith("pw.txt")
