"""安装版首次管理员账号：随机一次性口令（安全报告 H-01）。

全新安装不再用公开的 admin/admin123：安装时生成 16 位随机管理员密码，写进
first-login.txt，用户装完凭它登录，登录后在「系统设置 → 修改密码」里改。
生产环境仍然拒绝默认账号。

这里不启动真实 PostgreSQL（那属于 Windows 安装验收），而是把安装器真正会写出来的
aims.env 内容喂给应用的配置与首次建账号逻辑，验证“装完能用随机初始口令登录”这条链。
"""
from __future__ import annotations

from pathlib import Path

import pytest
from pydantic import ValidationError
from sqlalchemy import select

from app.core import security
from app.core.config import Settings, settings
from app.db import init_db as init_mod
from app.deploy import conf, provision
from app.deploy.paths import Layout
from app.models.system import User

LONG_KEY = "k" * 8 + "Xy7-" * 12


@pytest.fixture()
def layout(tmp_path: Path, monkeypatch) -> Layout:
    monkeypatch.setenv("AIMS_DATA_ROOT", str(tmp_path / "data"))
    lay = Layout(root=tmp_path / "app")
    lay.config_dir.mkdir(parents=True, exist_ok=True)
    return lay


def _installer_env(layout: Layout, *, secrets: dict | None = None, admin_username: str = "admin") -> dict[str, str]:
    # 默认用一个旧版默认口令作夹具（测试数据；产品源码里已无该明文）：
    # 覆盖“旧 secrets 升级”路径，即 admin_account_env 应走开发管理员分支、不写 BOOTSTRAP。
    sec = {"SECRET_KEY": LONG_KEY, "DB_PASSWORD": "dbpw", "DB_SUPERUSER_PASSWORD": "supw",
           "ADMIN_PASSWORD": "admin"}
    sec.update(secrets or {})
    return conf.build_env(layout, {"pg": {"host": "127.0.0.1", "app_user": "aims", "database": "aims"}},
                          sec, port=55432, api_port=8000, admin_username=admin_username)


def _apply_to_global_settings(monkeypatch, env: dict[str, str]) -> None:
    """把安装器写出的与管理员相关的配置项落到应用的 settings 上（等价于启动时读 aims.env）。"""
    parsed = Settings(_env_file=None, **{k: v for k, v in env.items()
                                         if k in {"APP_ENV", "BOOTSTRAP_ADMIN_USERNAME", "BOOTSTRAP_ADMIN_PASSWORD",
                                                  "ALLOW_DEV_ADMIN", "DEV_ADMIN_USERNAME", "DEV_ADMIN_PASSWORD",
                                                  "SECRET_KEY"}})
    for name in ("APP_ENV", "BOOTSTRAP_ADMIN_USERNAME", "BOOTSTRAP_ADMIN_PASSWORD", "ALLOW_DEV_ADMIN",
                 "DEV_ADMIN_USERNAME", "DEV_ADMIN_PASSWORD"):
        monkeypatch.setattr(settings, name, getattr(parsed, name))


# --------------------------------------------------------------------------- secrets / env
def test_fresh_secrets_admin_password_is_random(layout: Layout, tmp_path, monkeypatch):
    """安全报告 H-01：全新安装的管理员口令是随机生成的，不再是公开的 admin123。"""
    pw = conf.ensure_secrets(layout)["ADMIN_PASSWORD"]
    assert pw != "admin123" and pw != "admin"
    assert len(pw) == 16
    assert all(c in "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789" for c in pw)
    # 两次全新安装生成不同的口令。
    assert conf.ensure_secrets(layout)["ADMIN_PASSWORD"] == pw  # 同一 secrets 文件不重复生成
    monkeypatch.setenv("AIMS_DATA_ROOT", str(tmp_path / "data2"))
    other = Layout(root=tmp_path / "app2")
    assert conf.ensure_secrets(other)["ADMIN_PASSWORD"] != pw


def test_fresh_install_env_injects_random_bootstrap_password(layout: Layout):
    """全新安装：aims.env 用 BOOTSTRAP_ADMIN_* 写随机口令，不再依赖空库自动建默认账号。"""
    env = _installer_env(layout, secrets={"ADMIN_PASSWORD": conf.new_bootstrap_password()})
    assert env["BOOTSTRAP_ADMIN_USERNAME"] == "admin"
    assert len(env["BOOTSTRAP_ADMIN_PASSWORD"]) == 16
    assert env["BOOTSTRAP_ADMIN_PASSWORD"] != "admin123"
    # 不写 ALLOW_DEV_ADMIN：以后把 APP_ENV 改成 production 时配置里没有强制开启默认账号的项
    assert "ALLOW_DEV_ADMIN" not in env
    assert env["APP_ENV"] == "development"
    text = conf.render_env(env)
    assert "BOOTSTRAP_ADMIN_PASSWORD" in text


def test_custom_password_still_goes_through_bootstrap(layout: Layout):
    env = _installer_env(layout, secrets={"ADMIN_PASSWORD": "Rea1-Strong-Pw-42"})
    assert env["BOOTSTRAP_ADMIN_USERNAME"] == "admin"
    assert env["BOOTSTRAP_ADMIN_PASSWORD"] == "Rea1-Strong-Pw-42"
    assert "DEV_ADMIN_USERNAME" not in env


def test_legacy_random_secret_on_upgrade_keeps_bootstrap_behaviour(layout: Layout):
    legacy = conf.new_bootstrap_password()
    env = _installer_env(layout, secrets={"ADMIN_PASSWORD": legacy})
    assert env["BOOTSTRAP_ADMIN_PASSWORD"] == legacy


# --------------------------------------------------------------------------- 装完能登录
def test_installed_admin_can_log_in_with_random_initial_password(anon_client, db_session, layout, monkeypatch):
    """安全报告 H-01：装完凭随机初始口令登录；公开的 admin/admin123 登录不上。"""
    pw = conf.new_bootstrap_password()
    env = _installer_env(layout, secrets={"ADMIN_PASSWORD": pw})
    _apply_to_global_settings(monkeypatch, env)
    monkeypatch.setattr(init_mod, "BOOTSTRAP_ADMIN_CREATED", False)

    init_mod._seed_roles(db_session)
    init_mod._bootstrap_admin(db_session)

    assert provision._bootstrap_admin_created() is True      # provision 据此写 first-login.txt
    u = db_session.scalar(select(User).where(User.username == "admin"))
    assert u and u.is_superuser and u.is_active
    r = anon_client.post("/api/v1/auth/login", json={"username": "admin", "password": pw})
    assert r.status_code == 200 and r.json()["access_token"]
    assert anon_client.post("/api/v1/auth/login",
                            json={"username": "admin", "password": "admin123"}).status_code == 401


def test_custom_admin_username_gets_random_password(anon_client, db_session, layout, monkeypatch):
    """自定义用户名 + 旧版默认口令路径：建账号时改发随机口令，返回给调用方。"""
    env = _installer_env(layout, admin_username="ops")
    assert env["DEV_ADMIN_USERNAME"] == "ops"
    _apply_to_global_settings(monkeypatch, env)
    monkeypatch.setattr(init_mod, "BOOTSTRAP_ADMIN_CREATED", False)
    init_mod._seed_roles(db_session)
    one_time = init_mod._bootstrap_admin(db_session)
    assert one_time and one_time != "admin123" and len(one_time) == 16
    assert [u.username for u in db_session.scalars(select(User)).all()] == ["ops"]
    r = anon_client.post("/api/v1/auth/login", json={"username": "ops", "password": one_time})
    assert r.status_code == 200
    assert anon_client.post("/api/v1/auth/login",
                            json={"username": "ops", "password": "admin123"}).status_code == 401


def test_provision_flag_is_read_live_not_copied_at_import(db_session, monkeypatch):
    """回归：provision 曾 `from init_db import BOOTSTRAP_ADMIN_CREATED`，拿到的永远是导入时的 False，
    first-login.txt 因此从未写出。"""
    monkeypatch.setattr(init_mod, "BOOTSTRAP_ADMIN_CREATED", False)
    assert provision._bootstrap_admin_created() is False
    monkeypatch.setattr(init_mod, "BOOTSTRAP_ADMIN_CREATED", True)
    assert provision._bootstrap_admin_created() is True


# --------------------------------------------------------------------------- 生产环境仍拒绝
def test_production_never_allows_the_default_account(layout: Layout):
    env = _installer_env(layout)
    prod = Settings(_env_file=None, APP_ENV="production", SECRET_KEY=LONG_KEY,
                    TRUSTED_PROXY_IPS="10.0.0.1", SEED_DEMO_DATA=False)
    assert prod.dev_admin_allowed is False
    # 同一份安装配置只把 APP_ENV 换成 production：没有任何项强制开启默认账号，应用照常构造
    cfg = {k: env[k] for k in ("SECRET_KEY",)}
    again = Settings(_env_file=None, APP_ENV="production", TRUSTED_PROXY_IPS="10.0.0.1",
                     SEED_DEMO_DATA=False, **cfg)
    assert again.dev_admin_allowed is False


def test_production_refuses_to_start_when_default_account_is_forced(layout: Layout):
    with pytest.raises(ValidationError):
        Settings(_env_file=None, APP_ENV="production", SECRET_KEY=LONG_KEY, TRUSTED_PROXY_IPS="10.0.0.1",
                 SEED_DEMO_DATA=False, ALLOW_DEV_ADMIN=True)


def test_production_bootstrap_does_not_create_default_admin(db_session, monkeypatch):
    monkeypatch.setattr(settings, "APP_ENV", "production")
    monkeypatch.setattr(settings, "BOOTSTRAP_ADMIN_USERNAME", "")
    monkeypatch.setattr(settings, "BOOTSTRAP_ADMIN_PASSWORD", "")
    monkeypatch.setattr(settings, "ALLOW_DEV_ADMIN", None)
    init_mod._seed_roles(db_session)
    init_mod._bootstrap_admin(db_session)
    assert db_session.scalar(select(User)) is None


# --------------------------------------------------------------------------- first-login.txt
def test_first_login_file_for_random_account(layout: Layout):
    """安全报告 H-01：first-login.txt 写随机初始口令，不再写 admin/admin123。"""
    pw = conf.new_bootstrap_password()
    path = conf.write_first_login_credentials(layout, username="admin", password=pw, api_port=8000)
    text = path.read_text(encoding="utf-8")
    assert "用户名：admin" in text and f"初始密码：{pw}" in text
    assert "admin123" not in text
    assert "系统设置 → 修改密码" in text
    assert "127.0.0.1:8000" in text


def test_legacy_default_password_admin_is_still_treated_as_default(layout: Layout):
    """旧版 secrets.json 里存的默认口令是 admin：重新 provision 不能把它当“自定义口令”去走强度校验而起不来。"""
    env = _installer_env(layout, secrets={"ADMIN_PASSWORD": "admin"})
    assert "BOOTSTRAP_ADMIN_PASSWORD" not in env
    path = conf.write_first_login_credentials(layout, username="admin", password="admin", api_port=8000)
    text = path.read_text(encoding="utf-8")
    # 文件原样写传入的口令（旧版把 admin 改写成另一默认值的行为已移除：账号实际创建时
    # 用的就是传入值或随机值，改写只会让文件与真实口令不一致），但仍按“默认账号”提示改密。
    assert "初始密码：admin" in text
    assert "首次登录时系统会要求先" in text
