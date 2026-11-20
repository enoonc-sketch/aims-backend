"""Auth end-to-end + enforcement tests.

Before this change, `auth.py` and `system.py` had *zero* test coverage, and
every other router had no auth at all — so nothing here was actually being
verified. These tests cover both directions:

1. The real login/me flow works with a real JWT (no dependency override).
2. A representative sample of write endpoints across the previously-open
   routers reject unauthenticated requests with 401, and accept them once
   logged in — proving the JWT framework is no longer decorative.
3. Read (GET) endpoints are intentionally left open (unauthenticated), which
   is the documented scope of this pass ("at least write operations").
4. get_current_superuser actually blocks non-superusers (audit logs).

Uses `anon_client` (real auth enforcement, no override) throughout, logging
in for real via /auth/login where a request needs to succeed.
"""
from app.core.security import hash_password
from app.models.system import User


def _make_user(db_session, *, username="alice", password="s3cret-pw", is_superuser=False, is_active=True):
    user = User(
        username=username,
        hashed_password=hash_password(password),
        full_name="Test User",
        is_active=is_active,
        is_superuser=is_superuser,
    )
    db_session.add(user)
    db_session.flush()
    return user, password


def _login(anon_client, username, password):
    resp = anon_client.post("/api/v1/auth/login", json={"username": username, "password": password})
    assert resp.status_code == 200, resp.text
    return resp.json()["access_token"]


def test_login_and_me_round_trip(anon_client, db_session):
    _make_user(db_session, username="bob", password="hunter2000")
    db_session.commit()

    resp = anon_client.post("/api/v1/auth/login", json={"username": "bob", "password": "wrong"})
    assert resp.status_code == 401

    token = _login(anon_client, "bob", "hunter2000")
    me = anon_client.get("/api/v1/auth/me", headers={"Authorization": f"Bearer {token}"})
    assert me.status_code == 200
    assert me.json()["username"] == "bob"

    # No token at all -> 401, not a silent "anonymous" pass-through.
    resp = anon_client.get("/api/v1/auth/me")
    assert resp.status_code == 401


def test_disabled_user_cannot_login(anon_client, db_session):
    _make_user(db_session, username="disabled-user", password="whatever123", is_active=False)
    db_session.commit()
    resp = anon_client.post("/api/v1/auth/login", json={"username": "disabled-user", "password": "whatever123"})
    assert resp.status_code == 403


def test_communication_test_requires_auth(anon_client):
    """The generic host/port probe must not be callable by anyone who can
    merely reach the API — that's exactly the network-probe-as-a-service
    concern this endpoint was flagged for."""
    resp = anon_client.post(
        "/api/v1/communication/test",
        json={"host": "127.0.0.1", "port": 1, "protocol": "MQTT", "timeout": 1},
    )
    assert resp.status_code == 401


def test_write_endpoints_reject_anonymous_across_routers(anon_client, db_session):
    """Sample one write endpoint from each business router that used to have
    no auth at all, and confirm it now rejects an anonymous caller."""
    cases = [
        ("post", "/api/v1/devices", {"device_code": "AUTH-DEV-1", "name": "x", "protocol": "Modbus TCP"}),
        ("post", "/api/v1/gateways", {"gateway_code": "AUTH-GW-1", "name": "x"}),
        ("post", "/api/v1/alarms", {"device_id": 1, "message": "x", "severity": "warning"}),
        ("post", "/api/v1/assets", {"asset_code": "AUTH-AST-1", "name": "x"}),
        ("post", "/api/v1/lab/samples", {"device_id": 1, "component_name": "x"}),
        ("post", "/api/v1/knowledge/documents", {"title": "x", "content": "x"}),
        ("post", "/api/v1/maintenance/work-orders", {"title": "x", "device_id": 1}),
        ("post", "/api/v1/measurements", {"device_id": 1, "component_name": "x", "value": 1.0}),
    ]
    for method, path, payload in cases:
        resp = getattr(anon_client, method)(path, json=payload)
        assert resp.status_code == 401, f"{method.upper()} {path} should require auth, got {resp.status_code}: {resp.text}"


def test_write_endpoint_succeeds_once_authenticated(anon_client, db_session):
    # H-04 之后：光登录不够，写操作还要操作级权限。无角色用户仍 403，
    # 有 engineer 角色（device.write）才能建设备。
    from app.db import init_db as init_mod
    from app.models.system import Role, UserRole

    init_mod._seed_roles(db_session)
    init_mod._seed_permissions(db_session)
    db_session.commit()
    writer, _ = _make_user(db_session, username="writer", password="writer-pw-123")
    db_session.commit()
    token = _login(anon_client, "writer", "writer-pw-123")
    body = {"device_code": "AUTH-DEV-OK", "name": "x", "protocol": "Modbus TCP"}

    resp = anon_client.post(
        "/api/v1/devices",
        json=body,
        headers={"Authorization": f"Bearer {token}"},
    )
    assert resp.status_code == 403, resp.text
    assert "device.write" in resp.json()["detail"]

    role = db_session.query(Role).filter(Role.code == "engineer").one()
    db_session.add(UserRole(user_id=writer.id, role_id=role.id))
    db_session.commit()
    resp = anon_client.post(
        "/api/v1/devices",
        json=body,
        headers={"Authorization": f"Bearer {token}"},
    )
    assert resp.status_code == 201, resp.text


def test_read_endpoints_require_auth_now(anon_client):
    """AIMS 1.0 phase-1 hardening (report item H-1): the previous pass left
    reads open; every business GET now requires a logged-in caller, including
    the routers that only ever had GETs (devices/alarms/assets/gateways)."""
    for path in ("/api/v1/devices", "/api/v1/alarms", "/api/v1/assets", "/api/v1/gateways"):
        resp = anon_client.get(path)
        assert resp.status_code == 401, f"GET {path} should require auth now, got {resp.status_code}"
    # The previously-unauthenticated write-back endpoint GET /ai/health/{id}
    # (it inserts an AIHealthScore row) must reject anonymous callers too.
    resp = anon_client.get("/api/v1/ai/health/1")
    assert resp.status_code == 401
    # And the vendor-account-metadata endpoints are superuser-only.
    resp = anon_client.get("/api/v1/external/sources")
    assert resp.status_code == 401


def test_audit_logs_require_superuser(anon_client, db_session):
    _make_user(db_session, username="regular-joe", password="joe-pw-12345", is_superuser=False)
    db_session.commit()
    token = _login(anon_client, "regular-joe", "joe-pw-12345")

    resp = anon_client.get("/api/v1/system/audit-logs", headers={"Authorization": f"Bearer {token}"})
    assert resp.status_code == 403

    # Anonymous doesn't even get that far -> 401 before the superuser check.
    resp = anon_client.get("/api/v1/system/audit-logs")
    assert resp.status_code == 401
