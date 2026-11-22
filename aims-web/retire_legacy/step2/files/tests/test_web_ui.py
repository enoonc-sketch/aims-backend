"""1.2：界面只有 web_dist（aims-web）。/ui → /app/；旧版 frontend.html、/legacy、/cores 静态目录都已下线。"""
import inspect

import pytest


def test_root_reports_ui(client):
    from app.main import WEB_DIST
    assert client.get("/").json()["ui"] == ("/ui" if WEB_DIST else None)


def test_ui_redirects_to_app(client):
    from app.main import WEB_DIST
    r = client.get("/ui", follow_redirects=False)
    if WEB_DIST is None:
        assert r.status_code == 404 and "web_dist" in r.json()["detail"]
    else:
        assert r.status_code == 307 and r.headers["location"] == "/app/"


@pytest.mark.parametrize("path", ["/legacy", "/frontend.html", "/cores/index.json", "/cores/ai/diagnosis_rules.json"])
def test_retired_paths_are_gone(client, path):
    # /cores 以前给旧版界面加载 JS，同时也让规则包 JSON 未登录可下载
    assert client.get(path).status_code == 404


def test_legacy_symbols_removed():
    from app import main
    for name in ("FRONTEND_PATH", "_find_frontend", "LEGACY_UI_ENABLED", "serve_legacy_ui"):
        assert not hasattr(main, name), name


def test_web_static_cache_headers(client):
    from app.main import WEB_DIST
    if WEB_DIST is None:
        pytest.skip("web_dist not built")
    r = client.get("/app/")
    assert r.status_code == 200 and r.headers.get("cache-control") == "no-cache"
    assets = sorted((WEB_DIST / "assets").glob("*.js"))
    if assets:
        assert "immutable" in client.get(f"/app/assets/{assets[0].name}").headers.get("cache-control", "")


def test_csp_forbids_inline_script(client):
    csp = client.get("/").headers.get("content-security-policy", "")
    assert "script-src 'self';" in csp and "script-src 'self' 'unsafe-inline'" not in csp


def test_components_reports_web_ui_only(client):
    names = {c["name"] for c in client.get("/api/v1/system/components").json()["components"]}
    assert "Web UI (aims-web)" in names
    assert not any("frontend" in n.lower() or "legacy" in n.lower() for n in names)


def test_doctor_requires_web_dist():
    from app.deploy import doctor
    src = inspect.getsource(doctor)
    assert '"web_dist" / "index.html"' in src and "frontend.html" not in src


def test_manifest_has_no_frontend_js_and_cdns_not_allowed():
    from app.services import ai_cores
    ids = {e["id"] for e in ai_cores.load_manifest()}
    assert not ids & {"xlsx", "chartjs", "chartjs-adapter-date"}
    assert not {"xlsx", "chartjs"} & {e["id"] for e in ai_cores._FALLBACK_MANIFEST}
    for host in ("cdn.sheetjs.com", "cdn.jsdelivr.net"):
        with pytest.raises(ValueError):
            ai_cores._assert_allowed_download_host(f"https://{host}/x.js")


def test_rule_packs_still_load():
    from app.services import ai_cores
    assert all(c["available"] for c in ai_cores.list_ai_cores())
