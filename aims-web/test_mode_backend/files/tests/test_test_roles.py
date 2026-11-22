"""测试环境多角色账号（app/services/test_roles.py）"""
# secret-scan: allow-file —— 测试模式约定口令（密码=用户名），只在测试中使用
import pytest

from app.core.config import settings
from app.models.system import AuditLog, Role, User, UserRole
from app.services import test_roles

ROLES = [("operator", "operator"), ("maintainer", "maintainer"), ("engineer", "engineer"), ("viewer", "viewer")]


@pytest.fixture
def roles(db_session):
    for code in {r for _, r in ROLES}:
        if db_session.query(Role).filter_by(code=code).first() is None:
            db_session.add(Role(code=code, name=code))
    db_session.flush()


@pytest.fixture
def enabled(monkeypatch):
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: True))


@pytest.fixture
def disabled(monkeypatch):
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: False))


def _roles_of(db, user):
    return {r.code for r in db.query(Role).join(UserRole, UserRole.role_id == Role.id).filter(UserRole.user_id == user.id)}


def test_creates_one_account_per_role(db_session, roles, enabled):
    out = test_roles.ensure_test_role_accounts(db_session)
    assert set(out.values()) == {"created"}
    for username, code in ROLES:
        u = db_session.query(User).filter_by(username=username).one()
        assert u.is_active and not u.is_superuser
        assert _roles_of(db_session, u) == {code}


@pytest.mark.parametrize("username,code", ROLES)
def test_login_works_without_forced_change_and_has_only_its_role(anon_client, db_session, roles, enabled, username, code):
    test_roles.ensure_test_role_accounts(db_session)
    r = anon_client.post("/api/v1/auth/login", json={"username": username, "password": username})
    assert r.status_code == 200, r.text
    assert r.json().get("must_change_password") in (False, None)
    me = anon_client.get("/api/v1/auth/me", headers={"Authorization": "Bearer " + r.json()["access_token"]}).json()
    assert me["roles"] == [code] and me["is_superuser"] is False


def test_reset_restores_our_own_test_account(db_session, roles, enabled):
    """我们建的测试账号被人改乱了（停用、升超管、多挂角色）→ 恢复成标准测试账号。"""
    test_roles.ensure_test_role_accounts(db_session)
    u = db_session.query(User).filter_by(username="operator").one()
    u.is_superuser = True
    u.is_active = False
    db_session.add(UserRole(user_id=u.id, role_id=db_session.query(Role).filter_by(code="engineer").one().id))
    db_session.flush()
    assert test_roles.ensure_test_role_accounts(db_session)["operator"] == "reset"
    db_session.refresh(u)
    assert u.is_active and not u.is_superuser and _roles_of(db_session, u) == {"operator"}


def test_real_account_with_same_name_is_never_touched(db_session, roles, enabled):
    """复测报告中风险：库里已有同名真实账号（强密码、超管、多角色）时，测试模式也不能把它改成弱口令。"""
    from app.core.security import hash_password, verify_password
    real = User(username="maintainer", full_name="张工", is_active=True, is_superuser=True,
                **{"hashed_password": hash_password("Real-Pass-2026!")})
    db_session.add(real)
    db_session.flush()
    eng = db_session.query(Role).filter_by(code="engineer").one()
    db_session.add(UserRole(user_id=real.id, role_id=eng.id))
    db_session.flush()
    out = test_roles.ensure_test_role_accounts(db_session)
    assert out["maintainer"] == "skipped-real-account"
    db_session.refresh(real)
    assert real.is_superuser and real.full_name == "张工"
    assert verify_password("Real-Pass-2026!", real.hashed_password)
    assert not verify_password("maintainer", real.hashed_password)
    assert _roles_of(db_session, real) == {"engineer"}


def test_turning_test_mode_off_disables_weak_accounts(db_session, roles, monkeypatch):
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: True))
    test_roles.ensure_test_role_accounts(db_session)
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: False))
    out = test_roles.ensure_test_role_accounts(db_session)
    assert set(out) == {u for u, _ in ROLES} and set(out.values()) == {"disabled"}
    assert all(not db_session.query(User).filter_by(username=u).one().is_active for u, _ in ROLES)
    assert db_session.query(AuditLog).filter_by(action="SECURITY_TEST_ACCOUNT_DISABLED").count() == len(ROLES)


def test_off_mode_leaves_changed_passwords_alone(db_session, roles, disabled):
    from app.core.security import hash_password
    db_session.add(User(username="operator", full_name="real", is_active=True, is_superuser=False,
                        **{"hashed_password": hash_password("Real-Pass-2026!")}))
    db_session.flush()
    assert test_roles.ensure_test_role_accounts(db_session) == {}
    assert db_session.query(User).filter_by(username="operator").one().is_active


def test_off_by_default_creates_nothing(db_session, roles):
    assert settings.TEST_ADMIN_DEFAULT is False
    assert test_roles.ensure_test_role_accounts(db_session) == {}
    assert db_session.query(User).filter_by(username="viewer").first() is None


def test_endpoint_lists_accounts_without_passwords(anon_client, enabled):
    body = anon_client.get("/api/v1/auth/test-mode").json()
    assert body["enabled"] is True
    assert [a["username"] for a in body["accounts"]] == ["admin", "operator", "maintainer", "engineer", "viewer"]
    assert "password" not in str(body).lower()


def test_endpoint_off(anon_client, disabled):
    assert anon_client.get("/api/v1/auth/test-mode").json() == {"enabled": False, "username": None, "accounts": []}
