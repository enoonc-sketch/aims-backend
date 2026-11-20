"""首次用默认口令登录必须先改密码（1.0.14 合并版：admin/admin 与 admin123 都算默认口令）。

令牌签发时若账号仍在用默认口令就打 pwd_default 标记（与数据库 must_change_password 列并存）；
带标记的令牌只能访问改密码相关接口，其余接口一律 403。改完密码重新签发的令牌不带标记。
403 detail 统一为小写 password_change_required（1.0.13 的 API 契约；fix-3 原版是大写长句）。
"""

from __future__ import annotations

import pytest

from app.core import security
from app.core.config import settings
from app.models.system import User

STRONG = "Str0ng-Passw0rd!2026"


@pytest.fixture()
def default_admin(db_session, monkeypatch):
    monkeypatch.setattr(settings, "ALLOW_DEV_ADMIN", True)
    u = User(username="admin", hashed_password=security.hash_password("admin"), is_superuser=True, is_active=True)
    db_session.add(u)
    db_session.commit()
    return u


def _login(c, user="admin", pw="admin"):
    r = c.post("/api/v1/auth/login", json={"username": user, "password": pw})
    assert r.status_code == 200, r.text
    return r.json()


def _h(tok):
    return {"Authorization": "Bearer " + tok["access_token"]}


def test_default_password_login_is_flagged_and_blocked(anon_client, default_admin):
    tok = _login(anon_client)
    assert tok["must_change_password"] is True
    r = anon_client.get("/api/v1/devices", headers=_h(tok))
    assert r.status_code == 403 and r.json()["detail"] == "password_change_required"  # 1.0.14 统一小写契约
    assert anon_client.get("/api/v1/system/settings", headers=_h(tok)).status_code == 403
    # 安全报告 H-03：ingest 根本不认用户令牌（只认网关密钥），所以这里是 401 而不是
    # 403——被标记的账号连 ingest 的门都摸不到，改密后也一样得走网关密钥。
    assert anon_client.post("/api/v1/communication/ingest", headers=_h(tok),
                            json={"gateway_code": "X", "points": [{"tag_address": "1", "value": 1}]}).status_code == 401
    me = anon_client.get("/api/v1/auth/me", headers=_h(tok))
    assert me.status_code == 200 and me.json()["must_change_password"] is True


def test_changing_the_password_unlocks_everything(anon_client, default_admin):
    tok = _login(anon_client)
    r = anon_client.post("/api/v1/auth/change-password", headers=_h(tok),
                         json={"current_password": "admin", "new_password": STRONG})
    assert r.status_code == 200, r.text
    new = r.json()
    assert new["must_change_password"] is False
    assert anon_client.get("/api/v1/devices", headers=_h(new)).status_code == 200
    assert anon_client.get("/api/v1/auth/me", headers=_h(new)).json()["must_change_password"] is False
    assert anon_client.post("/api/v1/auth/login", json={"username": "admin", "password": "admin"}).status_code == 401
    assert _login(anon_client, pw=STRONG)["must_change_password"] is False


def test_cannot_set_a_weak_password_while_forced(anon_client, default_admin):
    tok = _login(anon_client)
    for weak in ("admin888", "admin"):
        r = anon_client.post("/api/v1/auth/change-password", headers=_h(tok),
                             json={"current_password": "admin", "new_password": weak})
        assert r.status_code == 422
    assert anon_client.get("/api/v1/devices", headers=_h(tok)).status_code == 403


def test_refresh_keeps_the_flag_until_password_changed(anon_client, default_admin):
    tok = _login(anon_client)
    r = anon_client.post("/api/v1/auth/refresh", json={"refresh_token": tok["refresh_token"]})
    assert r.status_code == 200 and r.json()["must_change_password"] is True
    assert anon_client.get("/api/v1/devices", headers=_h(r.json())).status_code == 403


def test_strong_password_account_is_not_flagged(anon_client, db_session, monkeypatch):
    monkeypatch.setattr(settings, "ALLOW_DEV_ADMIN", True)
    db_session.add(User(username="admin", hashed_password=security.hash_password(STRONG), is_superuser=True, is_active=True))
    db_session.commit()
    tok = _login(anon_client, pw=STRONG)
    assert tok["must_change_password"] is False
    assert anon_client.get("/api/v1/devices", headers=_h(tok)).status_code == 200


def test_other_usernames_with_password_admin_are_not_flagged(anon_client, db_session, monkeypatch):
    monkeypatch.setattr(settings, "ALLOW_DEV_ADMIN", True)
    db_session.add(User(username="someone", hashed_password=security.hash_password("admin"), is_active=True))
    db_session.commit()
    assert _login(anon_client, "someone", "admin")["must_change_password"] is False


def test_not_flagged_when_dev_admin_is_not_allowed(anon_client, db_session, monkeypatch):
    monkeypatch.setattr(settings, "ALLOW_DEV_ADMIN", False)
    db_session.add(User(username="admin", hashed_password=security.hash_password("admin"), is_superuser=True, is_active=True))
    db_session.commit()
    assert _login(anon_client)["must_change_password"] is False
