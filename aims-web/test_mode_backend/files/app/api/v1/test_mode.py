"""测试模式探测：GET /api/v1/auth/test-mode（无需登录）。

只告诉界面"后端是否开着测试账号"以及有哪些测试账号，**从不返回口令**。界面据此在登录页显示"测试登录"：
  - TEST_ADMIN_DEFAULT=false（默认、生产）：enabled=false，按钮不出现；
  - 开启时：后端配置校验已保证 非生产 + 只监听 127.0.0.1，局域网的人连不上。
约定：测试账号的密码与用户名相同（admin/admin、operator/operator …），由界面按约定填入。
"""
from fastapi import APIRouter

from app.core.config import settings

router = APIRouter(prefix="/auth", tags=["Auth"])


@router.get("/test-mode")
def test_mode() -> dict:
    if not settings.test_admin_active:
        return {"enabled": False, "username": None, "accounts": []}
    from app.services.test_roles import public_list
    return {
        "enabled": True,
        "username": "admin",
        "accounts": [{"username": "admin", "role": "superuser", "name": "测试管理员"}, *public_list()],
    }
