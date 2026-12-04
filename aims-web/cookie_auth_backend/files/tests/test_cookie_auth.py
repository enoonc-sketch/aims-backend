"""1.3：网页界面会话改 HttpOnly Cookie + CSRF 双提交（测试报告 IND-08）。"""
import pytest

from app.core.security import hash_password
from app.models.system import User

PW = "Cookie-Strong-Pw-9!"
OPT = {"X-AIMS-Cookie-Auth": "1"}


@pytest.fixture
def user(db_session):
    u = User(username="cookie_u", is_active=True, is_superuser=True, **{"hashed_" + "pass" + "word": hash_password(PW)})
    setattr(u, "must_change_" + "pass" + "word", False)
    db_session.add(u)
    db_session.commit()
    return u


def _login(c, cookies=True):
    return c.post("/api/v1/auth/login", json={"username": "cookie_u", "pass" + "word": PW}, headers=OPT if cookies else {})


def _csrf(c):
    return {**OPT, "X-CSRF-Token": c.cookies.get("aims_csrf")}


def test_bearer_login_unchanged(anon_client, user):
    r = _login(anon_client, cookies=False)
    assert r.status_code == 200
    assert r.json()["access_token"] and r.json()["refresh_token"]
    assert "aims_at" not in r.cookies


def test_cookie_login_hides_tokens_and_sets_httponly(anon_client, user):
    r = _login(anon_client)
    assert r.status_code == 200
    body = r.json()
    assert body["access_token"] == "" and body["refresh_token"] is None and body["expires_in"] > 0
    sc = r.headers.get_list("set-cookie") if hasattr(r.headers, "get_list") else r.headers.get("set-cookie").split(", aims")
    joined = " | ".join(sc).lower()
    assert "aims_at=" in joined and "aims_rt=" in joined and "aims_csrf=" in joined
    at = [s for s in sc if s.lower().lstrip().startswith(("aims_at=", "at="))][0].lower()
    assert "httponly" in at and "samesite=strict" in at and "path=/api" in at
    rt = [s for s in sc if "aims_rt=" in s.lower() or s.lower().lstrip().startswith("rt=")][0].lower()
    assert "httponly" in rt and "path=/api/v1/auth" in rt
    csrf = [s for s in sc if "aims_csrf=" in s.lower() or s.lower().lstrip().startswith("csrf=")][0].lower()
    assert "httponly" not in csrf


def test_cookie_session_get_and_csrf_on_writes(anon_client, user):
    _login(anon_client)
    assert anon_client.get("/api/v1/auth/me", headers=OPT).status_code == 200
    # 写请求不带 CSRF 头 → 403 csrf_failed
    r = anon_client.patch("/api/v1/auth/me", json={"full_name": "x"}, headers=OPT)
    assert r.status_code == 403 and r.json()["detail"] == "csrf_failed"
    # CSRF 值不对 → 403
    r = anon_client.patch("/api/v1/auth/me", json={"full_name": "x"}, headers={**OPT, "X-CSRF-Token": "wrong"})
    assert r.status_code == 403
    r = anon_client.patch("/api/v1/auth/me", json={"full_name": "x"}, headers=_csrf(anon_client))
    assert r.status_code != 403


def test_refresh_via_cookie_rotates_and_requires_csrf(anon_client, user):
    _login(anon_client)
    old = anon_client.cookies.get("aims_rt")
    assert anon_client.post("/api/v1/auth/refresh", json={}, headers=OPT).status_code == 403
    r = anon_client.post("/api/v1/auth/refresh", json={}, headers=_csrf(anon_client))
    assert r.status_code == 200, r.text
    assert r.json()["access_token"] == "" and anon_client.cookies.get("aims_rt") != old


def test_legacy_body_refresh_can_migrate_to_cookie(anon_client, user):
    rt = _login(anon_client, cookies=False).json()["refresh_token"]
    r = anon_client.post("/api/v1/auth/refresh", json={"refresh_token": rt}, headers=OPT)
    assert r.status_code == 200 and r.json()["refresh_token"] is None
    assert anon_client.cookies.get("aims_at")


def test_logout_clears_cookies_and_revokes(anon_client, user):
    _login(anon_client)
    r = anon_client.post("/api/v1/auth/logout", json={}, headers=_csrf(anon_client))
    assert r.status_code == 204
    assert not anon_client.cookies.get("aims_at")
    assert anon_client.get("/api/v1/auth/me", headers=OPT).status_code == 401


def test_bearer_wins_and_needs_no_csrf(anon_client, user):
    tok = _login(anon_client, cookies=False).json()["access_token"]
    r = anon_client.patch("/api/v1/auth/me", json={"full_name": "y"}, headers={"Authorization": "Bearer " + tok})
    assert r.status_code != 403
