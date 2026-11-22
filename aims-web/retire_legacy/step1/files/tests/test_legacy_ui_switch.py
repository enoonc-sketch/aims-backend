"""1.1 前端切换：/ui → /app/，旧版只在 AIMS_LEGACY_UI=1 时由 /legacy 提供。"""
import importlib

import pytest


def test_root_reports_ui(client):
    from app.main import WEB_DIST
    body = client.get("/").json()
    assert body["ui"] == ("/ui" if WEB_DIST else None)


def test_legacy_ui_off_by_default(client, monkeypatch):
    from app.main import LEGACY_UI_ENABLED
    if LEGACY_UI_ENABLED:
        pytest.skip("AIMS_LEGACY_UI is set in this environment")
    assert client.get("/legacy").status_code == 404


def test_env_flag_parsing(monkeypatch):
    from app import main
    for v in ("1", "true", "YES", " on "):
        monkeypatch.setenv("AIMS_LEGACY_UI", v)
        assert main._env_flag("AIMS_LEGACY_UI") is True
    for v in ("", "0", "false", "no"):
        monkeypatch.setenv("AIMS_LEGACY_UI", v)
        assert main._env_flag("AIMS_LEGACY_UI") is False


def test_web_static_cache_headers(client):
    from app.main import WEB_DIST
    if WEB_DIST is None:
        pytest.skip("web_dist not built")
    r = client.get("/app/")
    assert r.status_code == 200 and r.headers.get("cache-control") == "no-cache"
    assets = sorted((WEB_DIST / "assets").glob("*.js"))
    if assets:
        a = client.get(f"/app/assets/{assets[0].name}")
        assert "immutable" in a.headers.get("cache-control", "")


def test_components_reports_web_ui(client):
    data = client.get("/api/v1/system/components").json()
    web = next(c for c in data["components"] if c["name"] == "Web UI (aims-web)")
    assert web["status"] in ("installed", "missing")
    assert not any(c["name"] == "Frontend (单文件应用)" for c in data["components"])


def test_doctor_requires_web_dist_not_frontend_html():
    import inspect
    from app.deploy import doctor
    src = inspect.getsource(doctor)
    assert '"web_dist" / "index.html"' in src
    assert 'layout.root / "frontend.html"' not in src
