"""GET /api/v1/auth/test-mode"""


def test_test_mode_off_by_default(anon_client, monkeypatch):
    from app.core.config import settings
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: False))
    r = anon_client.get("/api/v1/auth/test-mode")
    assert r.status_code == 200 and r.json()["enabled"] is False and r.json()["accounts"] == []


def test_test_mode_on_never_returns_password(anon_client, monkeypatch):
    from app.core.config import settings
    monkeypatch.setattr(type(settings), "test_admin_active", property(lambda self: True))
    body = anon_client.get("/api/v1/auth/test-mode").json()
    assert body["enabled"] is True and body["username"] == "admin"
    assert "password" not in str(body).lower()
