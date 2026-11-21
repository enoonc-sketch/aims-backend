"""设置页“登录账号 / 权限设置”与托盘登录状态依赖的后端行为。"""
from __future__ import annotations

import time

import pytest

from app.core import security
from app.db import init_db as init_mod
from app.models.system import Role, User
from app.services import access

GOOD = "Correct-Horse-Battery-9"
NEWPW = "Another-Strong-Pw-77"


@pytest.fixture()
def seeded(db_session):
    init_mod._seed_roles(db_session)
    init_mod._seed_permissions(db_session)
    db_session.commit()
    return db_session


def _mk(db, name, superuser=False):
    u = User(username=name, hashed_password=security.hash_password(GOOD), is_active=True, is_superuser=superuser)
    db.add(u); db.commit(); db.refresh(u)
    return u


def _hdr(c, name):
    r = c.post("/api/v1/auth/login", json={"username": name, "password": GOOD})
    assert r.status_code == 200, r.text
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


def test_create_user_with_role_and_login(anon_client, seeded):
    _mk(seeded, "boss", True)
    hb = _hdr(anon_client, "boss")
    r = anon_client.post("/api/v1/system/users", headers=hb,
                         json={"username": "worker", "password": NEWPW, "roles": ["engineer"]})
    assert r.status_code == 201 and r.json()["roles"] == ["engineer"]
    listed = {u["username"]: u for u in anon_client.get("/api/v1/system/users", headers=hb).json()}
    assert listed["worker"]["roles"] == ["engineer"] and listed["boss"]["roles"] == []
    assert anon_client.post("/api/v1/auth/login", json={"username": "worker", "password": NEWPW}).status_code == 200


def test_unknown_role_is_rejected(anon_client, seeded):
    _mk(seeded, "boss", True)
    r = anon_client.post("/api/v1/system/users", headers=_hdr(anon_client, "boss"),
                         json={"username": "w2", "password": NEWPW, "roles": ["nope"]})
    assert r.status_code == 422


def test_non_superuser_cannot_manage_permissions(anon_client, seeded):
    _mk(seeded, "worker")
    hw = _hdr(anon_client, "worker")
    assert anon_client.get("/api/v1/system/role-permissions", headers=hw).status_code == 403
    assert anon_client.get("/api/v1/system/permissions", headers=hw).status_code == 403
    role = seeded.query(Role).filter(Role.code == "viewer").one()
    assert anon_client.put(f"/api/v1/system/roles/{role.id}/permissions", headers=hw,
                           json={"permissions": []}).status_code == 403


def test_role_permissions_edit_and_pages_in_me(anon_client, seeded):
    _mk(seeded, "boss", True); w = _mk(seeded, "worker")
    hb = _hdr(anon_client, "boss")
    # 新种子：每个现有角色默认拥有全部页面权限（升级前行为不变）
    viewer = {r["code"]: r for r in anon_client.get("/api/v1/system/role-permissions", headers=hb).json()}["viewer"]
    assert {"page.dash", "page.ai"} <= set(viewer["permissions"])
    # 分配角色，再把 viewer 收紧到只有看板和设备
    r = anon_client.put(f"/api/v1/system/users/{w.id}/roles", headers=hb, json={"roles": ["viewer"]})
    assert r.status_code == 200 and r.json()["roles"] == ["viewer"]
    r = anon_client.put(f"/api/v1/system/roles/{viewer['id']}/permissions", headers=hb,
                        json={"permissions": ["page.dash", "page.dev"]})
    assert r.status_code == 200 and r.json()["permissions"] == ["page.dash", "page.dev"]
    me = anon_client.get("/api/v1/auth/me", headers=_hdr(anon_client, "worker")).json()
    assert me["pages"] == ["dash", "dev"] and me["roles"] == ["viewer"] and "Viewer" in me["permission"]
    # 超级管理员不受限
    assert anon_client.get("/api/v1/auth/me", headers=hb).json()["pages"] is None


def test_role_less_legacy_user_is_unrestricted_and_admin_role_is_locked(anon_client, seeded):
    _mk(seeded, "boss", True); _mk(seeded, "legacy")
    assert anon_client.get("/api/v1/auth/me", headers=_hdr(anon_client, "legacy")).json()["pages"] is None
    admin_role = seeded.query(Role).filter(Role.code == "admin").one()
    r = anon_client.put(f"/api/v1/system/roles/{admin_role.id}/permissions",
                        headers=_hdr(anon_client, "boss"), json={"permissions": []})
    assert r.status_code == 400
    bad = seeded.query(Role).filter(Role.code == "viewer").one()
    r = anon_client.put(f"/api/v1/system/roles/{bad.id}/permissions",
                        headers=_hdr(anon_client, "boss"), json={"permissions": ["page.nope"]})
    assert r.status_code == 422


def test_page_seed_does_not_overwrite_admin_edits(seeded):
    from app.models.system import Permission, RolePermission
    viewer = seeded.query(Role).filter(Role.code == "viewer").one()
    seeded.query(RolePermission).filter(RolePermission.role_id == viewer.id).delete()
    seeded.commit()
    init_mod._seed_permissions(seeded); seeded.commit()          # 再启动一次
    assert seeded.query(RolePermission).filter(RolePermission.role_id == viewer.id).count() == 0


# ------------------------------------------------------------- 界面登录状态（托盘）
def test_ui_state_report_and_launcher_read(anon_client, seeded, monkeypatch):
    monkeypatch.setenv("AIMS_LAUNCHER_TOKEN", "tok-123")
    access.report_logout()
    _mk(seeded, "boss", True)
    assert anon_client.get("/api/v1/auth/ui-state", headers={"X-AIMS-Launcher": "tok-123"}).json()["logged_in"] is False
    hb = _hdr(anon_client, "boss")
    assert anon_client.post("/api/v1/auth/ui-state", headers=hb).status_code == 204
    snap = anon_client.get("/api/v1/auth/ui-state", headers={"X-AIMS-Launcher": "tok-123"}).json()
    assert snap["logged_in"] is True and snap["username"] == "boss" and "超级管理员" in snap["permission"]
    # 退出后（不带令牌上报 / 调 logout）都变成未登录
    assert anon_client.post("/api/v1/auth/ui-state").status_code == 204
    assert anon_client.get("/api/v1/auth/ui-state", headers={"X-AIMS-Launcher": "tok-123"}).json()["logged_in"] is False


def test_ui_state_read_needs_the_launcher_token(anon_client, monkeypatch):
    monkeypatch.setenv("AIMS_LAUNCHER_TOKEN", "tok-123")
    assert anon_client.get("/api/v1/auth/ui-state").status_code == 404
    assert anon_client.get("/api/v1/auth/ui-state", headers={"X-AIMS-Launcher": "wrong"}).status_code == 404
    monkeypatch.delenv("AIMS_LAUNCHER_TOKEN")
    assert anon_client.get("/api/v1/auth/ui-state", headers={"X-AIMS-Launcher": ""}).status_code == 404


def test_ui_state_expires_with_the_access_token(seeded):
    u = _mk(seeded, "boss", True)
    access.report_login(u, "x", time.time() - 1)
    assert access.snapshot()["logged_in"] is False
    access.report_login(u, "x", time.time() + 60)
    assert access.snapshot()["logged_in"] is True
    access.report_logout()


def test_logout_clears_ui_state(anon_client, seeded):
    _mk(seeded, "boss", True)
    r = anon_client.post("/api/v1/auth/login", json={"username": "boss", "password": GOOD}).json()
    hb = {"Authorization": f"Bearer {r['access_token']}"}
    anon_client.post("/api/v1/auth/ui-state", headers=hb)
    assert access.snapshot()["logged_in"] is True
    anon_client.post("/api/v1/auth/logout", headers=hb, json={"refresh_token": r["refresh_token"]})
    assert access.snapshot()["logged_in"] is False


# ------------------------------------------------------------- 托盘报警摘要
def _mk_alarm(db, severity, status="active", msg="x"):
    from app.models.alarm import Alarm
    from app.models.device import Device
    dev = db.query(Device).first()
    if dev is None:
        dev = Device(device_code="D1", name="d1"); db.add(dev); db.commit(); db.refresh(dev)
    a = Alarm(device_id=dev.id, severity=severity, status=status, message=msg)
    db.add(a); db.commit(); db.refresh(a)
    return a


def test_ui_state_alarm_summary(anon_client, seeded, monkeypatch):
    monkeypatch.setenv("AIMS_LAUNCHER_TOKEN", "tok-123")
    hdr = {"X-AIMS-Launcher": "tok-123"}
    assert "alarms" not in anon_client.get("/api/v1/auth/ui-state", headers=hdr).json()   # 默认不带，省得每 5 秒查库
    empty = anon_client.get("/api/v1/auth/ui-state?alarms=1", headers=hdr).json()["alarms"]
    assert empty == {"active": 0, "critical": 0, "max_id": 0, "latest": []}
    _mk_alarm(seeded, "warning", msg="压力偏低")
    resolved = _mk_alarm(seeded, "critical", status="resolved")
    crit = _mk_alarm(seeded, "critical", msg="温度过高" + "!" * 300)
    got = anon_client.get("/api/v1/auth/ui-state?alarms=1", headers=hdr).json()["alarms"]
    assert got["active"] == 2 and got["critical"] == 1
    assert got["max_id"] == crit.id and resolved.id < crit.id          # max_id 含已处理的，处理掉报警不会让它倒退
    assert [a["id"] for a in got["latest"]] == [crit.id, crit.id - 2]  # 只列未处理的，新的在前
    assert len(got["latest"][0]["message"]) == 120                     # 过长消息被截断
    # 补丁 1.0.14-p1：托盘列表要能点开设备
    assert got["latest"][0]["device_code"] == "D1" and got["latest"][0]["device_name"] == "d1"
    assert got["latest"][0]["triggered_at"]


def test_ui_state_alarm_summary_needs_the_launcher_token(anon_client, seeded, monkeypatch):
    monkeypatch.setenv("AIMS_LAUNCHER_TOKEN", "tok-123")
    assert anon_client.get("/api/v1/auth/ui-state?alarms=1").status_code == 404
    assert anon_client.get("/api/v1/auth/ui-state?alarms=1", headers={"X-AIMS-Launcher": "bad"}).status_code == 404


# ------------------------------------------------------------- P0（1.0.13）：操作级权限接线
# 复现先行：这些测试在接线前应失败（写端点只要求登录，operator 也能调通；
# operator/maintainer/auditor 角色与新权限码在种子里还不存在；删数据端点还没有）。
def _mk_role_user(db, name, roles):
    from app.models.system import UserRole
    u = _mk(db, name)
    for code in roles:
        role = db.query(Role).filter(Role.code == code).one()
        db.add(UserRole(user_id=u.id, role_id=role.id))
    db.commit()
    return u


def _mk_device_p0(db):
    from app.models.device import Device
    dev = db.query(Device).first()
    if dev is None:
        dev = Device(device_code="P0-DEV-1", name="p0 dev"); db.add(dev); db.commit(); db.refresh(dev)
    return dev


def _mk_import_batch_p0(db, device_id):
    from datetime import datetime, timezone
    from app.models.measurement import Measurement, MeasurementImport
    imp = MeasurementImport(file_name="p0.csv", device_id=device_id, row_count=1,
                            column_count=2, status="done", source="local")
    db.add(imp); db.flush()
    db.add(Measurement(time=datetime.now(timezone.utc), device_id=device_id,
                       component_name="CH4", value=1.0, import_id=imp.id))
    db.commit(); db.refresh(imp)
    return imp


def _rule_payload(device_id):
    return {"device_id": device_id, "component_name": "CH4", "rule_type": "threshold",
            "low_limit": 0.0, "high_limit": 10.0, "severity": "warning"}


def test_p0_seed_has_roles_and_permission_codes(anon_client, seeded):
    from app.models.system import Permission, RolePermission
    for code in ("operator", "maintainer"):
        assert seeded.query(Role).filter(Role.code == code).one_or_none() is not None, f"missing role {code}"
    for code in ("alarm.rule.write", "calibration.write", "data.delete", "audit.export"):
        assert seeded.query(Permission).filter(Permission.code == code).one_or_none() is not None, f"missing permission {code}"
    # operator 仅 ack（+只读），没有改限值/删数据；maintainer 可写标定；
    # audit.export 默认只在 admin 角色上（审计角色由管理员自建后授权限）。
    def perms_of(role_code):
        role = seeded.query(Role).filter(Role.code == role_code).one()
        return {p.code for p in seeded.query(Permission).join(
            RolePermission, RolePermission.permission_id == Permission.id).filter(
            RolePermission.role_id == role.id).all()}
    op = perms_of("operator")
    assert "alarm.ack" in op and "alarm.rule.write" not in op and "data.delete" not in op
    assert "calibration.write" in perms_of("maintainer")
    assert "audit.export" in perms_of("admin") and "audit.export" not in op
    assert "alarm.rule.write" in perms_of("admin") and "data.delete" in perms_of("admin")


def test_p0_operator_cannot_change_rule_limits_or_delete_data(anon_client, seeded):
    dev = _mk_device_p0(seeded)
    _mk_role_user(seeded, "op1", ["operator"])
    h = _hdr(anon_client, "op1")
    assert anon_client.post("/api/v1/alarms/rules", headers=h, json=_rule_payload(dev.id)).status_code == 403
    imp = _mk_import_batch_p0(seeded, dev.id)
    assert anon_client.delete(f"/api/v1/measurements/imports/{imp.id}", headers=h).status_code == 403
    # 但确认报警可以（operator 仅 ack）
    alarm = _mk_alarm(seeded, "warning")
    assert anon_client.post(f"/api/v1/alarms/{alarm.id}/acknowledge", headers=h).status_code == 200
    # 解决报警不行（alarm.close 不在 operator 权限里）
    assert anon_client.post(f"/api/v1/alarms/{alarm.id}/resolve", headers=h).status_code == 403


def test_p0_maintainer_can_write_calibration(anon_client, seeded):
    dev = _mk_device_p0(seeded)
    _mk_role_user(seeded, "mt1", ["maintainer"])
    h = _hdr(anon_client, "mt1")
    r = anon_client.post("/api/v1/maintenance/work-orders", headers=h,
                         json={"title": "Calibrate CH4", "order_type": "calibration",
                               "priority": "medium", "status": "open"})
    assert r.status_code == 201, r.text
    wo_id = r.json()["id"]
    # 标定工单的完成（写标定结果）同样放行
    r = anon_client.post(f"/api/v1/maintenance/work-orders/{wo_id}/complete", headers=h,
                         json={"action_taken": "zero/span calibration", "outcome": "fixed"})
    assert r.status_code == 200, r.text
    # 维修类工单本来就只要求登录，仍能建
    assert anon_client.post("/api/v1/maintenance/work-orders", headers=h,
                            json={"title": "Fix leak", "order_type": "repair",
                                  "priority": "medium", "status": "open"}).status_code == 201
    # 确认/解决报警可以；改报警限值不行
    alarm = _mk_alarm(seeded, "warning")
    assert anon_client.post(f"/api/v1/alarms/{alarm.id}/acknowledge", headers=h).status_code == 200
    assert anon_client.post(f"/api/v1/alarms/{alarm.id}/resolve", headers=h).status_code == 200
    assert anon_client.post("/api/v1/alarms/rules", headers=h, json=_rule_payload(dev.id)).status_code == 403


def test_p0_admin_role_and_superuser_have_full_access(anon_client, seeded):
    dev = _mk_device_p0(seeded)
    _mk_role_user(seeded, "adm1", ["admin"])
    h = _hdr(anon_client, "adm1")
    assert anon_client.post("/api/v1/alarms/rules", headers=h, json=_rule_payload(dev.id)).status_code == 201
    imp = _mk_import_batch_p0(seeded, dev.id)
    assert anon_client.delete(f"/api/v1/measurements/imports/{imp.id}", headers=h).status_code == 204
    assert anon_client.get("/api/v1/system/audit/export", headers=h).status_code == 200
    _mk(seeded, "boss", True)
    hb = _hdr(anon_client, "boss")
    assert anon_client.post("/api/v1/alarms/rules", headers=hb, json=_rule_payload(dev.id)).status_code == 201
    imp2 = _mk_import_batch_p0(seeded, dev.id)
    assert anon_client.delete(f"/api/v1/measurements/imports/{imp2.id}", headers=hb).status_code == 204


def test_p0_unauthenticated_write_endpoints_return_401(anon_client, seeded):
    dev = _mk_device_p0(seeded)
    imp = _mk_import_batch_p0(seeded, dev.id)
    alarm = _mk_alarm(seeded, "warning")
    assert anon_client.post("/api/v1/alarms/rules", json=_rule_payload(dev.id)).status_code == 401
    assert anon_client.post(f"/api/v1/alarms/{alarm.id}/acknowledge").status_code == 401
    assert anon_client.post(f"/api/v1/alarms/{alarm.id}/resolve").status_code == 401
    assert anon_client.post("/api/v1/maintenance/work-orders",
                            json={"title": "Cal", "order_type": "calibration"}).status_code == 401
    assert anon_client.delete(f"/api/v1/measurements/imports/{imp.id}").status_code == 401
    assert anon_client.get("/api/v1/system/audit/export").status_code == 401


def test_p0_viewer_cannot_write_calibration_or_delete(anon_client, seeded):
    dev = _mk_device_p0(seeded)
    _mk_role_user(seeded, "vw1", ["viewer"])
    h = _hdr(anon_client, "vw1")
    assert anon_client.post("/api/v1/maintenance/work-orders", headers=h,
                            json={"title": "Cal", "order_type": "calibration"}).status_code == 403
    imp = _mk_import_batch_p0(seeded, dev.id)
    assert anon_client.delete(f"/api/v1/measurements/imports/{imp.id}", headers=h).status_code == 403
    assert anon_client.post("/api/v1/alarms/rules", headers=h, json=_rule_payload(dev.id)).status_code == 403
