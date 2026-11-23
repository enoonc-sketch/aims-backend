"""阶段 A 权限矩阵扫测：匿名与 viewer 角色不得执行任何业务写接口。

覆盖全部注册的写端点（POST/PUT/PATCH/DELETE），路径参数以 1 替换：
  * 匿名请求必须 401/403（白名单除外）；
  * viewer 角色（只读：仅 page.* 页面权限，无任何操作权限码）必须 403（白名单除外）。

白名单 = tools/audit_api_permissions.py 的 PUBLIC_ALLOWLIST 写端点
（login / refresh / communication/ingest 网关密钥鉴权 / auth/ui-state 托盘上报），
外加账号自助接口（change-password、PATCH /auth/me、logout）：这些是每个登录用户
对自己账号的操作，强制改密流程依赖 change-password，不能挂业务权限码。
"""
from __future__ import annotations

import re

import pytest
from fastapi.routing import APIRoute

from app.core import security
from app.db import init_db as init_mod
from app.main import app
from app.models.system import Role, User, UserRole

GOOD = "Correct-Horse-Battery-9"

PUBLIC_WRITE_ENDPOINTS = {
    ("POST", "/api/v1/auth/login"),
    ("POST", "/api/v1/auth/refresh"),
    ("POST", "/api/v1/communication/ingest"),  # H-03 网关密钥鉴权
    ("POST", "/api/v1/auth/ui-state"),         # 托盘登录状态上报（可选鉴权）
    # 账号自助接口：改自己密码 / 改自己资料 / 退出登录，不挂业务权限码
    ("POST", "/api/v1/auth/change-password"),
    ("PATCH", "/api/v1/auth/me"),
    ("POST", "/api/v1/auth/logout"),           # 可选鉴权：无令牌时幂等 204
    # 模板个人/读类操作（阶段 A 有意不挂 template.write，见 test_template_auth）：
    # 收藏、设默认是使用者个人偏好；批量导出是读类操作（单条导出本就是 GET）。
    ("POST", "/api/v1/templates/{template_id}/favorite"),
    ("POST", "/api/v1/templates/{template_id}/default"),
    ("POST", "/api/v1/templates/export/batch"),
}


def _all_write_routes() -> list[tuple[str, str]]:
    routes = []
    for route in app.routes:
        if not isinstance(route, APIRoute):
            continue
        for method in route.methods or []:
            if method in {"POST", "PUT", "PATCH", "DELETE"}:
                if (method, route.path) not in PUBLIC_WRITE_ENDPOINTS:
                    routes.append((method, route.path))
    return sorted(set(routes))


WRITE_ROUTES = _all_write_routes()


def _concrete(path: str) -> str:
    return re.sub(r"\{[^}]+\}", "1", path)


@pytest.mark.parametrize("method,path", WRITE_ROUTES)
def test_anonymous_cannot_access_any_write_endpoint(anon_client, method: str, path: str):
    """未携带凭证直接请求任何业务写接口，必须 401/403。"""
    resp = anon_client.request(method, _concrete(path), json={})
    assert resp.status_code in {401, 403}, (
        f"匿名请求 {method} {path} 返回了 {resp.status_code}，应被登录门拦截"
    )


@pytest.fixture()
def viewer_headers(anon_client, db_session):
    """种子角色/权限后建一个 viewer 角色用户并登录拿令牌。"""
    init_mod._seed_roles(db_session)
    init_mod._seed_permissions(db_session)
    db_session.commit()
    user = User(username="rbac-sweep-viewer", hashed_password=security.hash_password(GOOD),
                is_active=True, is_superuser=False)
    db_session.add(user)
    db_session.flush()
    viewer = db_session.query(Role).filter(Role.code == "viewer").one()
    db_session.add(UserRole(user_id=user.id, role_id=viewer.id))
    db_session.commit()
    r = anon_client.post("/api/v1/auth/login", json={"username": "rbac-sweep-viewer", "password": GOOD})
    assert r.status_code == 200, r.text
    return {"Authorization": f"Bearer {r.json()['access_token']}"}


@pytest.mark.parametrize("method,path", WRITE_ROUTES)
def test_viewer_cannot_execute_any_write_endpoint(anon_client, viewer_headers, method: str, path: str):
    """viewer（只读角色）调用任何业务写接口，必须 403。"""
    resp = anon_client.request(method, _concrete(path), headers=viewer_headers, json={})
    assert resp.status_code == 403, (
        f"Viewer 调用 {method} {path} 未被 403 拦截，实际状态码: {resp.status_code}"
    )
