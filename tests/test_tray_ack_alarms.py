"""托盘一键确认报警（补丁 1.0.14-p1）：POST /auth/ui-state/alarms/ack。"""
import time

import pytest

from app.models.alarm import Alarm
from app.models.device import Device
from app.models.system import AuditLog, User
from app.services import access

URL = "/api/v1/auth/ui-state/alarms/ack"
HDR = {"X-AIMS-Launcher": "tok-123"}


@pytest.fixture(autouse=True)
def _launcher_token(monkeypatch):
    monkeypatch.setenv("AIMS_LAUNCHER_TOKEN", "tok-123")
    access.report_logout()
    yield
    access.report_logout()


def _user(db, name, su=False):
    u = User(username=name, is_active=True, is_superuser=su, **{"hashed_" + "password": "x"})
    db.add(u)
    db.commit()
    db.refresh(u)
    return u


def _alarms(db, n):
    dev = Device(device_code="T-ACK", name="t")
    db.add(dev)
    db.commit()
    out = []
    for i in range(n):
        a = Alarm(device_id=dev.id, severity="warning", status="active", message=f"m{i}")
        db.add(a)
        db.commit()
        db.refresh(a)
        out.append(a)
    return out


def _login_ui(user):
    access.report_login(user, "x", time.time() + 600)


def test_requires_launcher_token(anon_client, db_session):
    assert anon_client.post(URL, json={"ids": [1]}).status_code == 404
    assert anon_client.post(URL, json={"ids": [1]}, headers={"X-AIMS-Launcher": "bad"}).status_code == 404


def test_rejects_bad_ids(anon_client, db_session):
    for body in ({}, {"ids": []}, {"ids": ["1"]}, {"ids": [True]}, {"ids": list(range(51))}):
        assert anon_client.post(URL, json=body, headers=HDR).status_code == 422, body


def test_nobody_signed_in_is_409(anon_client, db_session):
    a = _alarms(db_session, 1)[0]
    r = anon_client.post(URL, json={"ids": [a.id]}, headers=HDR)
    assert r.status_code == 409
    db_session.refresh(a)
    assert a.status == "active"


def test_user_without_permission_is_409(anon_client, db_session):
    u = _user(db_session, "viewer1")          # 无角色 → 无 alarm.ack
    _login_ui(u)
    assert anon_client.get("/api/v1/auth/ui-state", headers=HDR).json()["can_ack_alarms"] is False
    a = _alarms(db_session, 1)[0]
    assert anon_client.post(URL, json={"ids": [a.id]}, headers=HDR).status_code == 409


def test_expired_ui_session_is_409(anon_client, db_session):
    u = _user(db_session, "boss", su=True)
    access.report_login(u, "x", time.time() - 1)
    a = _alarms(db_session, 1)[0]
    assert anon_client.post(URL, json={"ids": [a.id]}, headers=HDR).status_code == 409


def test_acks_only_listed_active_alarms_and_audits(anon_client, db_session):
    u = _user(db_session, "boss", su=True)
    _login_ui(u)
    assert anon_client.get("/api/v1/auth/ui-state", headers=HDR).json()["can_ack_alarms"] is True
    a1, a2, a3 = _alarms(db_session, 3)
    a2.status = "resolved"
    db_session.commit()
    r = anon_client.post(URL, json={"ids": [a1.id, a2.id, 99999]}, headers=HDR)
    assert r.status_code == 200, r.text
    body = r.json()
    assert body["acknowledged"] == [a1.id] and sorted(body["skipped"]) == sorted([a2.id, 99999])
    assert body["by"] == "boss"
    for a in (a1, a2, a3):
        db_session.refresh(a)
    assert a1.status == "acknowledged" and a1.acknowledged_by == u.id and a1.acknowledged_at
    assert a2.status == "resolved" and a3.status == "active", "未列出的报警不得被顺带确认"
    log = db_session.query(AuditLog).filter_by(action="ALARM_ACK_TRAY").one()
    assert log.user_id == u.id and log.detail["ids"] == [a1.id]


def test_disabled_account_cannot_ack(anon_client, db_session):
    u = _user(db_session, "gone", su=True)
    _login_ui(u)
    u.is_active = False
    db_session.commit()
    a = _alarms(db_session, 1)[0]
    assert anon_client.post(URL, json={"ids": [a.id]}, headers=HDR).status_code == 409
