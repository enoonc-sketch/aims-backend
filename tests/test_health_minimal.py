"""健康端点与文档默认开关（安全报告 L-03）。"""
from app.deploy import conf
from app.deploy.paths import Layout


def test_health_returns_minimal_shape_only(client):
    # /health 未鉴权：只能有 status + version，不能泄漏 env、数据库类型、
    # 前端与模型目录路径。
    resp = client.get("/health")
    assert resp.status_code == 200, resp.text
    body = resp.json()
    assert body.get("status") == "ok"
    assert set(body.keys()) == {"status", "version"}


def test_build_env_disables_docs_by_default(tmp_path):
    layout = Layout(root=tmp_path / "app")
    secrets = {"SECRET_KEY": "k" * 40, "DB_PASSWORD": "x" * 20,
               "DB_SUPERUSER_PASSWORD": "y" * 20, "ADMIN_PASSWORD": "z" * 16}
    values = conf.build_env(layout, {"pg": {}}, secrets, port=5432, api_port=8000)
    assert values["ENABLE_DOCS"] == "false"
