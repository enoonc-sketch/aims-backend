"""测试模式探测：GET /api/v1/auth/test-mode（无需登录）。

只告诉界面"后端是否开着测试账号"以及有哪些测试账号，**从不返回口令**。界面据此在登录页显示"测试登录"：
  - TEST_ADMIN_DEFAULT=false（默认、生产）：enabled=false，按钮不出现；
  - 开启时：后端配置校验已保证 非生产 + 只监听 127.0.0.1，局域网的人连不上。
约定：测试账号的密码与用户名相同（admin/admin、operator/operator …），由界面按约定填入。
"""
from fastapi import APIRouter, Request

from app.core.config import settings

router = APIRouter(prefix="/auth", tags=["Auth"])


@router.get("/test-mode")
def test_mode(request: Request) -> dict:
    from app.services.test_guard import scope_is_local
    # 非本机请求（局域网、反代）一律报告关闭：测试账号对它们也不可用，按钮就不该出现
    if not settings.test_admin_active or not scope_is_local(request.scope):
        return {"enabled": False, "username": None, "accounts": []}
    from app.services import test_admin
    from app.services.test_roles import public_list
    # admin 是真实账号（启动时被跳过）就不列出它，免得登录页出现点了必失败的按钮
    admin_ok = test_admin.LAST_RESULT in ("created", "reset", "ok")
    admin = [{"username": "admin", "role": "superuser", "name": "测试管理员"}] if admin_ok else []
    return {
        "enabled": True,
        "username": "admin" if admin_ok else None,
        "accounts": [*admin, *public_list()],
    }
