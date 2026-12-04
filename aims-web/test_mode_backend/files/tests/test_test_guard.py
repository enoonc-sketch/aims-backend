"""测试账号只能本机使用（app/services/test_guard.py）。

Starlette TestClient 的 client 是 ("testclient", 50000)，server 是 ("testserver", 80)，test_guard 把它们当回环；
这里通过构造 scope 和改 TestClient 的 client 地址来模拟局域网请求。
"""
# secret-scan: allow-file —— 测试模式约定口令（密码=用户名），只在测试中使用
import pytest
from fastapi.testclient import TestClient

from app.core.config import settings
from app.services import test_guard, test_roles


@pytest.fixture
def enabled(monkeypatch):
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: True))


def _scope(client="127.0.0.1", server="127.0.0.1", headers=()):
    return {"type": "http", "client": (client, 5000), "server": (server, 8000), "headers": list(headers)}


@pytest.mark.parametrize("scope,ok", [
    (_scope(), True),
    (_scope("::1", "::1"), True),
    (_scope("192.168.1.50", "192.168.1.20"), False),          # 局域网来的
    (_scope("127.0.0.1", "0.0.0.0"), False),                  # 监听在全部网卡上（Docker）
    (_scope("172.17.0.1", "172.17.0.2"), False),              # 容器网桥
    (_scope(headers=[(b"x-forwarded-for", b"10.0.0.8")]), False),  # 经反代
    (_scope(headers=[(b"forwarded", b"for=10.0.0.8")]), False),
])
def test_scope_is_local(scope, ok):
    assert test_guard.scope_is_local(scope) is ok


def test_non_test_usernames_always_allowed(enabled):
    class R:
        scope = _scope("192.168.1.50", "192.168.1.20")
    assert test_guard.test_account_allowed(R(), "alice") is True
    assert test_guard.test_account_allowed(R(), "operator") is False


def _remote_client(app_client: TestClient, monkeypatch, ip="192.168.1.50"):
    """让同一个 TestClient 发出的请求在 ASGI scope 里看起来来自局域网。"""
    from app.services import test_guard as tg
    monkeypatch.setattr(tg, "scope_is_local", lambda scope: False)
    return app_client


def test_remote_login_with_test_account_rejected_like_bad_password(anon_client, db_session, enabled, monkeypatch):
    from app.models.system import Role
    for code in ("operator",):
        if db_session.query(Role).filter_by(code=code).first() is None:
            db_session.add(Role(code=code, name=code))
    db_session.flush()
    test_roles.ensure_test_role_accounts(db_session)
    ok = anon_client.post("/api/v1/auth/login", json={"username": "operator", "password": "operator"})
    assert ok.status_code == 200                                        # 本机：能登录
    c = _remote_client(anon_client, monkeypatch)
    r = c.post("/api/v1/auth/login", json={"username": "operator", "password": "operator"})
    assert r.status_code == 401                                         # 局域网：和密码错误一样
    me = c.get("/api/v1/auth/me", headers={"Authorization": "Bearer " + ok.json()["access_token"]})
    assert me.status_code == 401                                        # 本机拿到的令牌拿去局域网用也不行


def test_test_mode_endpoint_reports_off_for_remote(anon_client, enabled, monkeypatch):
    assert anon_client.get("/api/v1/auth/test-mode").json()["enabled"] is True
    _remote_client(anon_client, monkeypatch)
    assert anon_client.get("/api/v1/auth/test-mode").json()["enabled"] is False


def test_changed_password_account_not_restricted(anon_client, db_session, enabled, monkeypatch):
    """同名但改过密码的真实账号不受"仅本机"限制（它不是弱口令测试账号）。"""
    from app.core.security import hash_password
    from app.models.system import User
    db_session.add(User(username="engineer", full_name="real", is_active=True, is_superuser=False,
                        **{"hashed_password": hash_password("Real-Pass-2026!")}))
    db_session.flush()
    _remote_client(anon_client, monkeypatch)
    r = anon_client.post("/api/v1/auth/login", json={"username": "engineer", "password": "Real-Pass-2026!"})
    assert r.status_code == 200
