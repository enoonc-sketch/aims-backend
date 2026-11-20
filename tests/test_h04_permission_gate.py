"""安全报告 H-04 回归测试：业务写操作必须挂操作级权限。

- 静态门：tools/security_audit.py scan_routes() 在当前路由表上零发现
  （写操作无权限即 fail；新增写接口忘挂权限会在这里被抓住）。
- 行为抽查：operator 建设备 403、engineer 建设备 201、viewer 建工单 403；
  新权限码已入库且按角色授对；豁免项（自己的收藏标记）仍只要求登录。
- 模板模块例外（H-04 修正）：授权是所有权制，不是操作权限制——任何
  登录用户都能建自己的模板（不要求 template.write），改/删限创建者
  或管理员（handler 内 _ensure_can_modify）；见
  tools/security_audit.py 的 OWNERSHIP_WRITE_PATHS。
"""
from __future__ import annotations

import pytest

from app.core import security
from app.db import init_db as init_mod
from app.models.system import Permission, Role, RolePermission, User, UserRole

GOOD = "Correct-Horse-Battery-9"

NEW_CODES = ("alarm.write", "asset.write", "lab.write",
             "template.write", "analysis.write", "maintenance.write")


@pytest.fixture()
def seeded(db_session):
    init_mod._seed_roles(db_session)
    init_mod._seed_permissions(db_session)
    db_session.commit()
    return db_session


def _mk_user(db, name, roles=(), superuser=False):
    u = User(username=name, hashed_password=security.hash_password(GOOD), is_active=True, is_superuser=superuser)
    db.add(u)
    db.commit()
    db.refresh(u)
    for code in roles:
        role = db.query(Role).filter(Role.code == code).one()
        db.add(UserRole(user_id=u.id, role_id=role.id))
    db.commit()
    return u


def _hdr(c, name):
    r = c.post("/api/v1/auth/login", json={"username": name, "password": GOOD})
    assert r.status_code == 200, r.text
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


def test_scan_routes_reports_no_findings():
    from tools.security_audit import scan_routes
    rows, problems = scan_routes()
    assert len(rows) >= 200, f"路由表只扫到 {len(rows)} 条，展开可能失效"
    assert problems == [], [f"{p.level} {p.key}: {p.title}" for p in problems]


def test_new_permission_codes_seeded_and_granted(seeded):
    for code in NEW_CODES:
        assert seeded.query(Permission).filter(Permission.code == code).one_or_none() is not None, code

    def perms_of(role_code):
        role = seeded.query(Role).filter(Role.code == role_code).one()
        return {p.code for p in seeded.query(Permission).join(
            RolePermission, RolePermission.permission_id == Permission.id).filter(
            RolePermission.role_id == role.id).all()}

    eng = perms_of("engineer")
    for code in NEW_CODES:
        assert code in eng, f"engineer 缺 {code}"
    for code in ("data.delete", "audit.export", "ai.admin"):
        assert code not in eng, f"engineer 不应有 {code}"
    assert "maintenance.write" in perms_of("maintainer")
    assert "device.write" not in perms_of("operator")
    assert "device.write" in perms_of("admin")


def test_operator_cannot_create_device_but_engineer_can(anon_client, seeded):
    _mk_user(seeded, "op1", ["operator"])
    _mk_user(seeded, "en1", ["engineer"])
    assert anon_client.post("/api/v1/devices", headers=_hdr(anon_client, "op1"),
                            json={"name": "D1", "device_code": "D1"}).status_code == 403
    r = anon_client.post("/api/v1/devices", headers=_hdr(anon_client, "en1"),
                         json={"name": "D1", "device_code": "D1"})
    assert r.status_code == 201, r.text


def test_viewer_cannot_create_work_order_but_maintainer_can(anon_client, seeded):
    _mk_user(seeded, "vw1", ["viewer"])
    _mk_user(seeded, "mt1", ["maintainer"])
    body = {"title": "Fix leak", "order_type": "repair", "priority": "medium", "status": "open"}
    assert anon_client.post("/api/v1/maintenance/work-orders",
                            headers=_hdr(anon_client, "vw1"), json=body).status_code == 403
    assert anon_client.post("/api/v1/maintenance/work-orders",
                            headers=_hdr(anon_client, "mt1"), json=body).status_code == 201


def test_operator_cannot_run_ai_but_engineer_can(anon_client, seeded):
    _mk_user(seeded, "op1", ["operator"])
    _mk_user(seeded, "en1", ["engineer"])
    # predict 需要真实设备/模型，权限门在业务之前：operator 应 403，
    # engineer 应越过权限门（之后可能 404/400，但不是 403）。
    assert anon_client.post("/api/v1/ai/predict", headers=_hdr(anon_client, "op1"),
                            json={"device_id": 999999}).status_code == 403
    assert anon_client.post("/api/v1/ai/predict", headers=_hdr(anon_client, "en1"),
                            json={"device_id": 999999}).status_code != 403


def test_favorite_stays_login_only_exemption(anon_client, seeded):
    # 注意：不能同时用 client fixture——它会全局覆盖 get_current_user，
    # anon_client 的请求也会被当成超管。超管在这里自己建。
    _mk_user(seeded, "op1", ["operator"])
    _mk_user(seeded, "boss", superuser=True)
    h = _hdr(anon_client, "op1")
    # 模板模块的授权是所有权制（H-04 修正）：任何登录用户都能建自己的
    # 模板，不要求 template.write；改/删才限创建者或管理员。
    r = anon_client.post("/api/v1/templates", headers=h,
                         json={"name": "T1", "category": "报表",
                               "content": {"a": 1}})
    assert r.status_code == 201, r.text
    # 超管建一个模板，operator 收藏它只要求登录（H-04 豁免：自己的标记）
    r = anon_client.post("/api/v1/templates", headers=_hdr(anon_client, "boss"),
                         json={"name": "T2", "category": "报表", "content": {"a": 1}})
    assert r.status_code == 201, r.text
    tid = r.json()["id"]
    r = anon_client.post(f"/api/v1/templates/{tid}/favorite", headers=h)
    assert r.status_code == 200, r.text
    assert r.json()["is_favorite"] is True
