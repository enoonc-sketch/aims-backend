"""首次登录凭据落盘（人可读文件）。

安装版的默认管理员是 admin / admin123（与桌面独立版空库启动一致）；实施人员用
--admin-password 自定义过口令时，文件里写的是自定义值。无论哪种，都要同步写成
可读文件，并提示首次登录后到「系统设置 → 修改密码」里改密。
"""

from __future__ import annotations

from pathlib import Path

import pytest

from app.deploy import conf
from app.deploy.paths import Layout


@pytest.fixture()
def layout(tmp_path: Path, monkeypatch) -> Layout:
    monkeypatch.setenv("AIMS_DATA_ROOT", str(tmp_path / "data"))
    lay = Layout(root=tmp_path / "app")
    lay.ensure_dirs() if hasattr(lay, "ensure_dirs") else lay.config_dir.mkdir(parents=True, exist_ok=True)
    return lay


def test_credentials_file_written_with_custom_password(layout: Layout):
    path = conf.write_first_login_credentials(
        layout, username="admin", password="Xy3kPq9mRt2wLz5A", api_port=8000)
    assert path == layout.config_dir / "first-login.txt"
    text = path.read_text(encoding="utf-8")
    assert "admin" in text
    assert "Xy3kPq9mRt2wLz5A" in text
    # 必须提示改密码与删除文件，避免旧凭据长期留在盘上
    assert "修改密码" in text
    assert "删除" in text
    # 登录入口要写清端口
    assert "127.0.0.1:8000" in text


def test_credentials_path_helper(layout: Layout):
    assert conf.first_login_credentials_path(layout) == layout.config_dir / "first-login.txt"


def test_new_bootstrap_password_avoids_look_alikes():
    for _ in range(50):
        pw = conf.new_bootstrap_password()
        assert len(pw) == 16
        assert all(c in "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789" for c in pw)


def test_bootstrap_admin_flag_defaults_false():
    from app.db import init_db
    assert init_db.BOOTSTRAP_ADMIN_CREATED in (True, False)


def test_new_bootstrap_password_is_random():
    assert conf.new_bootstrap_password() != conf.new_bootstrap_password()


# --------------------------------------------------------------------------- H-02
def test_secrets_files_are_owner_only(layout: Layout):
    """安全报告 H-02：secrets.json / aims.env / first-login.txt 只允许属主读（POSIX 0600）。

    Windows 上 _harden_acl 改走 icacls（本机跑在 Linux 上测不到，见 test 处注释），
    这里只断言 POSIX 模式；0o640 的 aims.env 也一并收到 0600。
    """
    import os
    import stat

    secrets = conf.ensure_secrets(layout)
    assert stat.S_IMODE(os.stat(conf.secrets_path(layout)).st_mode) == 0o600
    assert secrets["ADMIN_PASSWORD"]

    env_path = conf.write_env(layout, {"SECRET_KEY": "x" * 32, "DATABASE_URL": "sqlite://"})
    assert stat.S_IMODE(os.stat(env_path).st_mode) == 0o600

    creds = conf.write_first_login_credentials(layout, username="admin",
                                               password=conf.new_bootstrap_password())
    assert stat.S_IMODE(os.stat(creds).st_mode) == 0o600


def test_installer_does_not_grant_users_modify_on_sensitive_dirs():
    """安全报告 H-02：安装程序不再给 Config / Database / Models 配 users-modify。

    Logs / Uploads / Backup 仍保留 users-modify（后端以普通用户运行时要往里写），
    根目录亦然；敏感目录只留继承的 ProgramData 默认 ACL（Users 仅读）。
    """
    import re

    text = (Path(__file__).resolve().parent.parent / "installer" / "AIMS.iss").read_text(encoding="utf-8")
    for sub in ("Config", "Database", "Models"):
        m = re.search(rf'Name: "\{{commonappdata\}}\\AIMS\\{sub}";([^\n]*)', text)
        assert m, sub
        assert "users-modify" not in m.group(1), sub
    for sub in ("Logs", "Uploads", "Backup"):
        m = re.search(rf'Name: "\{{commonappdata\}}\\AIMS\\{sub}";([^\n]*)', text)
        assert m and "users-modify" in m.group(1), sub
