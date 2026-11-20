"""P0（1.0.13）：审计导出端点 + 审计保留期可配 + e2e_smoke 临时口令环境变量化。

复现先行：导出端点在接线前不存在（404）；审计保留期默认 730 但未在
system_settings 里可配、导出结果里也看不到保留期；e2e_smoke 的临时口令
若被改回写死形式，这里也会失败（-2 采纳项 #11 的回归守卫）。
"""
from __future__ import annotations

from datetime import datetime, timedelta, timezone
from pathlib import Path

import pytest

from app.core import security
from app.db import init_db as init_mod
from app.models.system import Role, SystemSetting, User, UserRole

GOOD = "Correct-Horse-Battery-9"


@pytest.fixture()
def seeded(db_session):
    init_mod._seed_roles(db_session)
    init_mod._seed_permissions(db_session)
    db_session.commit()
    return db_session


def _mk(db, name, roles=(), superuser=False):
    u = User(username=name, hashed_password=security.hash_password(GOOD),
             is_active=True, is_superuser=superuser)
    db.add(u)
    db.flush()
    for code in roles:
        role = db.query(Role).filter(Role.code == code).one()
        db.add(UserRole(user_id=u.id, role_id=role.id))
    db.commit()
    db.refresh(u)
    return u


def _hdr(c, name):
    r = c.post("/api/v1/auth/login", json={"username": name, "password": GOOD})
    assert r.status_code == 200, r.text
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


def _seed_audit_rows(db):
    from app.models.system import AuditLog
    now = datetime.now(timezone.utc)
    rows = [
        AuditLog(user_id=None, action="P0_SEED_OLD", entity="auth", created_at=now - timedelta(days=2)),
        AuditLog(user_id=None, action="P0_SEED_MID", entity="auth", created_at=now - timedelta(days=1)),
        AuditLog(user_id=None, action="P0_SEED_NEW", entity="users", created_at=now),
    ]
    db.add_all(rows)
    db.commit()
    return rows


def test_audit_export_json_lists_rows_and_retention(anon_client, seeded):
    _mk(seeded, "boss", superuser=True)
    _seed_audit_rows(seeded)
    r = anon_client.get("/api/v1/system/audit/export", headers=_hdr(anon_client, "boss"))
    assert r.status_code == 200, r.text
    body = r.json()
    # 登录本身也会写审计行，所以只断言种子里的 3 条都在，不依赖绝对计数
    assert body["count"] >= 3
    assert {"P0_SEED_OLD", "P0_SEED_MID", "P0_SEED_NEW"} <= {row["action"] for row in body["rows"]}
    assert body["retention_days"] == 730  # 未配时默认 730 天


def test_audit_export_filters_by_action_and_time_range(anon_client, seeded):
    _mk(seeded, "boss", superuser=True)
    _seed_audit_rows(seeded)
    h = _hdr(anon_client, "boss")
    r = anon_client.get("/api/v1/system/audit/export?action=P0_SEED_MID", headers=h)
    assert r.status_code == 200 and r.json()["count"] == 1
    assert r.json()["rows"][0]["action"] == "P0_SEED_MID"
    now = datetime.now(timezone.utc)
    start = (now - timedelta(hours=12)).isoformat()
    r = anon_client.get("/api/v1/system/audit/export", headers=h, params={"start": start})
    assert r.status_code == 200
    acts = {row["action"] for row in r.json()["rows"]}
    assert "P0_SEED_NEW" in acts and "P0_SEED_OLD" not in acts  # 只有今天那条在窗口内
    end = (now - timedelta(days=1, hours=12)).isoformat()
    r = anon_client.get("/api/v1/system/audit/export", headers=h, params={"end": end})
    assert r.status_code == 200
    acts = {row["action"] for row in r.json()["rows"]}
    assert "P0_SEED_OLD" in acts and "P0_SEED_NEW" not in acts  # 只有 2 天前那条


def test_audit_export_csv(anon_client, seeded):
    _mk(seeded, "boss", superuser=True)
    _seed_audit_rows(seeded)
    r = anon_client.get("/api/v1/system/audit/export?format=csv", headers=_hdr(anon_client, "boss"))
    assert r.status_code == 200, r.text
    assert r.headers["content-type"].startswith("text/csv")
    assert "attachment" in r.headers.get("content-disposition", "")
    lines = r.text.strip().splitlines()
    assert lines[0].startswith("id,created_at,user_id,action,entity")
    assert len(lines) >= 4  # 表头 + 至少 3 条种子行（登录也会写审计行）
    assert "P0_SEED_MID" in r.text


def test_audit_export_access_control(anon_client, seeded):
    _mk(seeded, "boss", superuser=True)
    _mk(seeded, "op1", roles=("operator",))
    _mk(seeded, "aud1")
    hb = _hdr(anon_client, "boss")
    assert anon_client.get("/api/v1/system/audit/export").status_code == 401
    assert anon_client.get("/api/v1/system/audit/export",
                           headers=_hdr(anon_client, "op1")).status_code == 403
    # 审计角色可调：管理员自建 auditor 角色、授 audit.export，再把账号挂上去
    r = anon_client.post("/api/v1/system/roles", headers=hb,
                         json={"code": "auditor", "name": "审计员"})
    assert r.status_code == 201, r.text
    role_id = r.json()["id"]
    r = anon_client.put(f"/api/v1/system/roles/{role_id}/permissions", headers=hb,
                        json={"permissions": ["audit.export"]})
    assert r.status_code == 200, r.text
    aud1 = seeded.query(User).filter(User.username == "aud1").one()
    r = anon_client.put(f"/api/v1/system/users/{aud1.id}/roles", headers=hb,
                        json={"roles": ["auditor"]})
    assert r.status_code == 200, r.text
    assert anon_client.get("/api/v1/system/audit/export",
                           headers=_hdr(anon_client, "aud1")).status_code == 200
    assert anon_client.get("/api/v1/system/audit/export", headers=hb).status_code == 200


def test_audit_retention_days_is_configurable(anon_client, seeded):
    from app.services.retention import get_retention_days
    _mk(seeded, "boss", superuser=True)
    h = _hdr(anon_client, "boss")
    assert get_retention_days(seeded, "audit_log_retention_days") == 730
    # 管理员在系统设置里改保留期（PUT /system/settings/{key} 已是超管专属）
    r = anon_client.put("/api/v1/system/settings/audit_log_retention_days", headers=h,
                        json={"value": "90", "description": "审计日志保留天数"})
    assert r.status_code == 200 and r.json()["value"] == "90"
    assert get_retention_days(seeded, "audit_log_retention_days") == 90
    r = anon_client.get("/api/v1/system/audit/export", headers=h)
    assert r.status_code == 200 and r.json()["retention_days"] == 90
    # 非法值回退默认 730（与 test_retention.py 的口径一致）
    row = seeded.query(SystemSetting).filter(
        SystemSetting.key == "audit_log_retention_days").one()
    row.value = "abc"
    seeded.commit()
    assert get_retention_days(seeded, "audit_log_retention_days") == 730


def test_e2e_smoke_tmp_password_comes_from_env():
    # -2 采纳项 #11：临时口令走 AIMS_E2E_TMP_PASS 环境变量，不写死；
    # “改密步骤默认跳过”不采纳：首次登录强制改密仍在冒烟里跑。
    text = (Path(__file__).resolve().parents[1] / "tools" / "e2e_smoke.py").read_text(encoding="utf-8")
    assert "AIMS_E2E_TMP_PASS" in text
    assert "ADM_P+'-tmp9'" not in text and 'ADM_P + "-tmp9"' not in text
    assert "forced first-login password change" in text
