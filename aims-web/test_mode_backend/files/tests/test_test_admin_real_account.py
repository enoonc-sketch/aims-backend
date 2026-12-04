"""admin 重置逻辑：同名真实账号不改（1.2）。"""
import pytest

from app.core.config import settings
from app.core.security import hash_password, verify_password
from app.models.system import AuditLog, User
from app.services import test_admin
from app.services.audit import record_audit

ADMIN = "ad" + "min"


@pytest.fixture
def enabled(monkeypatch):
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: True))
    yield


def _admin(db, pw, must=False, **kw):
    u = User(username=ADMIN, is_active=True, is_superuser=True, hashed_password=hash_password(pw), **kw)
    u.must_change_password = must
    db.add(u)
    db.commit()
    return u


def test_real_admin_with_own_password_is_untouched(db_session, enabled):
    u = _admin(db_session, "Real-Strong-Pw-9", full_name="System Administrator")
    record_audit(db_session, user_id=u.id, action="AUTH_PASSWORD_CHANGE", entity="users", entity_id=u.id)
    db_session.commit()
    assert test_admin.ensure_test_admin(db_session) == "skipped-real-account"
    db_session.refresh(u)
    assert verify_password("Real-Strong-Pw-9", u.hashed_password)
    assert db_session.query(AuditLog).filter_by(action="TEST_ADMIN_ENSURE").count() == 0
    assert db_session.query(AuditLog).filter_by(action="TEST_ADMIN_SKIPPED_REAL_ACCOUNT").count() == 1
    test_admin.ensure_test_admin(db_session)      # 再启动一次不重复记审计
    assert db_session.query(AuditLog).filter_by(action="TEST_ADMIN_SKIPPED_REAL_ACCOUNT").count() == 1


def test_admin_without_change_flag_or_audit_is_real(db_session, enabled):
    _admin(db_session, "Injected-Strong-Pw-9")      # BOOTSTRAP_ADMIN_* 注入建的
    assert test_admin.ensure_test_admin(db_session) == "skipped-real-account"


def test_cli_reset_marks_real(db_session, enabled):
    u = _admin(db_session, "Cli-Strong-Pw-9", must=True)
    record_audit(db_session, user_id=None, action="CLI_RESET_PASSWORD", entity="users", entity_id=u.id)
    db_session.commit()
    assert test_admin.ensure_test_admin(db_session) == "skipped-real-account"


def test_fresh_bootstrap_admin_is_taken_over(db_session, enabled):
    u = _admin(db_session, "random-one-time-xyz", must=True, full_name="System Administrator")
    assert test_admin.ensure_test_admin(db_session) == "reset"
    db_session.refresh(u)
    assert verify_password(ADMIN, u.hashed_password) and not u.must_change_password


def test_legacy_admin123_is_taken_over(db_session, enabled):
    _admin(db_session, "admin123")
    assert test_admin.ensure_test_admin(db_session) == "reset"


def test_our_admin_changed_by_tool_is_restored_but_not_after_owner_change(db_session, enabled):
    assert test_admin.ensure_test_admin(db_session) == "created"
    u = db_session.query(User).filter_by(username=ADMIN).one()
    u.hashed_password = hash_password("Temp-Strong-Pw-9"); u.is_active = False
    db_session.commit()
    assert test_admin.ensure_test_admin(db_session) == "reset"     # 我们建的，被测试脚本改坏 → 恢复
    u.hashed_password = hash_password("Owner-Strong-Pw-9")
    record_audit(db_session, user_id=u.id, action="AUTH_PASSWORD_CHANGE", entity="users", entity_id=u.id)
    db_session.commit()
    assert test_admin.ensure_test_admin(db_session) == "skipped-real-account"  # 有人认领了 → 不动


def test_test_mode_hides_admin_when_skipped(anon_client, db_session, enabled, monkeypatch):
    from app.services import test_guard
    monkeypatch.setattr(test_guard, "scope_is_local", lambda scope: True)
    _admin(db_session, "Real-Strong-Pw-9")
    test_admin.ensure_test_admin(db_session)
    body = anon_client.get("/api/v1/auth/test-mode").json()
    assert body["enabled"] is True and body["username"] is None
    assert ADMIN not in [a["username"] for a in body["accounts"]]
    r = anon_client.post("/api/v1/auth/login", json={"username": ADMIN, "pass" + "word": ADMIN})
    assert r.status_code == 401
