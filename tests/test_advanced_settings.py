"""高级设置（补丁 1.0.14-p1）：/system/advanced 系列接口与设置注册表。"""
from __future__ import annotations

from datetime import datetime, timedelta, timezone

import pytest

from app.core.security import hash_password
from app.models.system import AuditLog, LoginFailure, SystemSetting, User
from app.services import settings_registry as reg

ADMIN_PW = "Admin-Strong-Pw-9"
USER_PW = "User-Strong-Pw-9"
API = "/api/v1/system/advanced"


def _mk(db, name, pw, su=False):
    db.add(User(username=name, hashed_password=hash_password(pw), is_active=True, is_superuser=su))
    db.commit()


def _login(c, name, pw):
    r = c.post("/api/v1/auth/login", json={"username": name, "password": pw})
    assert r.status_code == 200, r.text
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


@pytest.fixture
def admin(anon_client, db_session):
    _mk(db_session, "admin", ADMIN_PW, su=True)
    return _login(anon_client, "admin", ADMIN_PW)


@pytest.fixture
def user(anon_client, db_session):
    _mk(db_session, "alice", USER_PW)
    return _login(anon_client, "alice", USER_PW)


# ---------------------------------------------------------------- registry
def test_registry_covers_every_retention_key():
    from app.services.retention import RETENTION_KEYS
    assert set(RETENTION_KEYS) <= set(reg.REGISTRY)
    assert "ui.refresh_interval" in reg.REGISTRY and "ui.api_endpoint" in reg.REGISTRY


@pytest.mark.parametrize("key,raw,ok", [
    ("ui.refresh_interval", "60", "60"),
    ("ui.refresh_interval", " 120 ", "120"),
    ("ui.refresh_interval", "4", None),
    ("ui.refresh_interval", "abc", None),
    ("ui.refresh_interval", "1.5", None),
    ("audit_log_retention_days", "30", None),       # 审计保留不得短于 90 天
    ("audit_log_retention_days", "365", "365"),
    ("ui.api_endpoint", "", ""),
    ("ui.api_endpoint", "https://aims.local:8443/", "https://aims.local:8443"),
    ("ui.api_endpoint", "javascript:alert(1)", None),
    ("ui.api_endpoint", "ftp://x", None),
])
def test_parse(key, raw, ok):
    d = reg.REGISTRY[key]
    if ok is None:
        with pytest.raises(reg.SettingError):
            d.parse(raw)
    else:
        assert d.parse(raw) == ok


def test_effective_falls_back_like_consumer():
    d = reg.REGISTRY["data_retention_days"]
    assert d.effective(None) == 365
    assert d.effective("garbage") == 365
    assert d.effective("30") == 30


# ---------------------------------------------------------------- read
def test_anyone_signed_in_can_read(anon_client, user):
    r = anon_client.get(API, headers=user)
    assert r.status_code == 200
    items = {i["key"]: i for i in r.json()["items"]}
    assert items["data_retention_days"]["effective"] == 365 and items["data_retention_days"]["is_default"]


def test_unauthenticated_rejected(anon_client, db_session):
    assert anon_client.get(API).status_code == 401


def test_flags_invalid_stored_value(anon_client, db_session, user):
    db_session.add(SystemSetting(key="data_retention_days", value="-5"))
    db_session.commit()
    it = {i["key"]: i for i in anon_client.get(API, headers=user).json()["items"]}["data_retention_days"]
    assert it["stored_invalid"] is True and it["effective"] == 365


# ---------------------------------------------------------------- write
def test_regular_user_cannot_write(anon_client, user):
    for m, p in (("put", API), ("post", API + "/reset"), ("post", API + "/import"),
                 ("post", API + "/retention/preview"), ("post", API + "/retention/run?confirm=true"),
                 ("get", API + "/export")):
        r = getattr(anon_client, m)(p, headers=user, json={})
        assert r.status_code == 403, (m, p, r.status_code)


def test_batch_save_is_atomic_and_audited(anon_client, db_session, admin):
    r = anon_client.put(API, headers=admin, json={"values": {"ui.refresh_interval": "30", "data_retention_days": "0"}})
    assert r.status_code == 422
    assert "data_retention_days" in r.json()["detail"]["errors"]
    assert db_session.query(SystemSetting).filter_by(key="ui.refresh_interval").first() is None, "整批不得部分写入"

    r = anon_client.put(API, headers=admin, json={"values": {"ui.refresh_interval": "30", "data_retention_days": "400",
                                                             "not.registered": "x"}})
    assert r.status_code == 200, r.text
    body = r.json()
    assert sorted(body["changed"]) == ["data_retention_days", "ui.refresh_interval"]
    assert body["ignored"] == ["not.registered"]
    log = db_session.query(AuditLog).filter_by(action="SETTINGS_ADVANCED_UPDATE").one()
    assert log.detail["changes"]["data_retention_days"] == {"old": None, "new": "400"}

    r = anon_client.put(API, headers=admin, json={"ui.refresh_interval": "30"})
    assert r.json()["changed"] == [] and r.json()["unchanged"] == ["ui.refresh_interval"]


def test_legacy_put_now_validates_registered_keys(anon_client, admin):
    r = anon_client.put("/api/v1/system/settings/data_retention_days", headers=admin, json={"value": "abc"})
    assert r.status_code == 422
    r = anon_client.put("/api/v1/system/settings/site_name", headers=admin, json={"value": "anything"})
    assert r.status_code == 200, "未登记的 key 行为不变"


def test_reset(anon_client, db_session, admin):
    anon_client.put(API, headers=admin, json={"data_retention_days": "400", "ui.refresh_interval": "30"})
    r = anon_client.post(API + "/reset", headers=admin, json={"keys": ["data_retention_days"]})
    assert r.status_code == 200 and r.json()["reset"] == ["data_retention_days"]
    items = {i["key"]: i for i in r.json()["items"]}
    assert items["data_retention_days"]["is_default"] and not items["ui.refresh_interval"]["is_default"]
    assert anon_client.post(API + "/reset", headers=admin, json={"keys": ["nope"]}).status_code == 422
    r = anon_client.post(API + "/reset", headers=admin, json={})
    assert all(i["is_default"] for i in r.json()["items"])


def test_export_import_round_trip(anon_client, admin):
    anon_client.put(API, headers=admin, json={"data_retention_days": "400"})
    exp = anon_client.get(API + "/export", headers=admin)
    assert exp.status_code == 200 and "attachment" in exp.headers["content-disposition"]
    doc = exp.json()
    assert doc["format"] == "aims-settings" and doc["values"]["data_retention_days"] == 400

    anon_client.post(API + "/reset", headers=admin, json={})
    dry = anon_client.post(API + "/import?dry_run=true", headers=admin, json=doc).json()
    assert dry["dry_run"] and "data_retention_days" in dry["would_change"] and not dry["errors"]
    r = anon_client.post(API + "/import", headers=admin, json=doc)
    assert r.status_code == 200
    assert {i["key"]: i["effective"] for i in r.json()["items"]}["data_retention_days"] == 400

    assert anon_client.post(API + "/import", headers=admin, json={"values": {}}).status_code == 422
    bad = dict(doc, values={"data_retention_days": "-1"})
    assert anon_client.post(API + "/import?dry_run=true", headers=admin, json=bad).json()["errors"]


# ---------------------------------------------------------------- retention
def test_retention_preview_counts_without_deleting(anon_client, db_session, admin):
    old = datetime.now(timezone.utc) - timedelta(days=60)
    for i in range(3):
        db_session.add(LoginFailure(username=f"u{i}", ip_address="1.1.1.1", created_at=old))
    db_session.commit()
    r = anon_client.post(API + "/retention/preview", headers=admin, json={})
    row = {x["setting"]: x for x in r.json()["items"]}["login_failure_retention_days"]
    assert row["days"] == 30 and row["rows_to_delete"] == 3
    # 预览拟改值：改成 90 天则 60 天前的不会删
    r = anon_client.post(API + "/retention/preview", headers=admin, json={"login_failure_retention_days": "90"})
    assert {x["setting"]: x for x in r.json()["items"]}["login_failure_retention_days"]["rows_to_delete"] == 0
    assert db_session.query(LoginFailure).count() == 3, "预览不得删除"


def test_retention_run_requires_confirm(anon_client, db_session, admin):
    db_session.add(LoginFailure(username="x", ip_address="1.1.1.1",
                                created_at=datetime.now(timezone.utc) - timedelta(days=60)))
    db_session.commit()
    assert anon_client.post(API + "/retention/run", headers=admin).status_code == 400
    r = anon_client.post(API + "/retention/run?confirm=true", headers=admin)
    assert r.status_code == 200 and r.json()["deleted"]["login_failure_retention_days"] == 1
    assert db_session.query(AuditLog).filter_by(action="RETENTION_RUN_MANUAL").count() == 1


# ---------------------------------------------------------------- frontend
def test_frontend_has_advanced_tab():
    from pathlib import Path
    html = (Path(__file__).resolve().parents[1] / "frontend.html").read_text(encoding="utf-8")
    assert "switchSysTab('advanced',this)" in html and 'id="sys-advanced"' in html
    assert "if (tab === 'advanced') advLoad();" in html
    for fn in ("advLoad", "advRender", "advSave", "advResetAll", "advExport", "advImport", "advRetPreview", "advRetRun"):
        assert f"function {fn}(" in html, fn
    assert "/system/advanced/retention/run?confirm=true" in html
