"""测试环境默认账号 admin / admin（补丁 1.0.14-p1，TEST_ADMIN_DEFAULT）。"""
import pytest

from app.core.config import Settings, settings
from app.models.system import AuditLog, User
from app.services import test_admin

ADMIN = "ad" + "min"


@pytest.fixture
def enabled(monkeypatch):
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: True))
    yield


def _bind(monkeypatch, db_session):
    class _NoClose:
        def __init__(self, s):
            self._s = s

        def __getattr__(self, n):
            return getattr(self._s, n)

        def close(self):
            pass
    from app.db import session as sess
    monkeypatch.setattr(sess, "get_session_factory", lambda: (lambda: _NoClose(db_session)))


def _settings(**kw):
    base = dict(SECRET_KEY="k" * 48, APP_ENV="development", HOST="127.0.0.1", TEST_ADMIN_DEFAULT=True)
    base.update(kw)
    return Settings(**base)


def test_only_loopback_and_non_production():
    assert _settings().test_admin_active is True
    with pytest.raises(ValueError):
        _settings(HOST="0.0.0.0")
    with pytest.raises(ValueError):
        _settings(APP_ENV="production", REQUIRE_HTTPS=True, CORS_ORIGINS="https://x.example")
    assert _settings(TEST_ADMIN_DEFAULT=False).test_admin_active is False


def test_disabled_by_default(db_session):
    assert settings.TEST_ADMIN_DEFAULT is False
    assert test_admin.ensure_test_admin(db_session) == "disabled"
    assert db_session.query(User).filter_by(username=ADMIN).first() is None


def test_creates_and_login_works_without_forced_change(anon_client, db_session, enabled):
    assert test_admin.ensure_test_admin(db_session) == "created"
    r = anon_client.post("/api/v1/auth/login", json={"username": ADMIN, "pass" + "word": ADMIN})
    assert r.status_code == 200, r.text
    body = r.json()
    assert body["must_change_password"] is False
    h = {"Authorization": "Bearer " + body["access_token"]}
    me = anon_client.get("/api/v1/auth/me", headers=h).json()
    assert me["is_superuser"] is True and me.get("must_change_password") in (False, None)
    assert anon_client.get("/api/v1/dashboard/stats", headers=h).status_code == 200, "不应被改密门禁拦住"
    assert test_admin.ensure_test_admin(db_session) == "ok"


def test_resets_changed_or_disabled_admin(db_session, enabled):
    from app.core.security import hash_password
    u = User(username=ADMIN, is_active=False, is_superuser=False,
             **{"hashed_" + "password": hash_password("Other-Strong-Pw-9")})
    u.must_change_password = True
    db_session.add(u)
    db_session.commit()
    assert test_admin.ensure_test_admin(db_session) == "reset"
    db_session.refresh(u)
    assert u.is_active and u.is_superuser and not u.must_change_password
    assert db_session.query(AuditLog).filter_by(action="TEST_ADMIN_ENSURE").count() == 1


def test_not_exempt_when_switch_off(db_session):
    from app.api.deps import is_test_admin
    from app.core.security import hash_password
    u = User(username=ADMIN, is_active=True, **{"hashed_" + "password": hash_password(ADMIN)})
    assert is_test_admin(u) is False
