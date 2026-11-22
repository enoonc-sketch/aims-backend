"""Shared FastAPI dependencies."""
from typing import Optional
from fastapi import Depends, HTTPException, Request, status
from fastapi.security import HTTPAuthorizationCredentials, HTTPBearer
from sqlalchemy import select
from sqlalchemy.orm import Session
from app.core import audit_context
from app.core.config import settings
from app.core.security import decode_access_token, verify_password
from app.deploy.conf import DEFAULT_ADMIN_PASSWORD, LEGACY_DEFAULT_ADMIN_PASSWORDS
from app.db.session import get_db
from app.models.system import User, UserRole, Role, RolePermission, Permission

security_scheme = HTTPBearer(auto_error=False)

def get_current_user_optional(request: Request, db: Session = Depends(get_db), creds: Optional[HTTPAuthorizationCredentials] = Depends(security_scheme)) -> Optional[User]:
    token = creds.credentials if (creds is not None and creds.credentials) else None
    if token is None:
        # 1.3：浏览器界面的访问令牌在 HttpOnly Cookie 里；写请求必须通过 CSRF 双提交校验
        from app.core import auth_cookies
        token = auth_cookies.access_from_cookie(request)
        if token is None:
            return None
        if not auth_cookies.csrf_ok(request):
            request.state.csrf_failed = True
            return None
        request.state.cookie_auth = True
    payload = decode_access_token(token)
    if not payload or "sub" not in payload: return None
    # fix-3 的令牌标记：仍在用默认口令时签发方打上 pwd_default（见 auth._issue_tokens）。
    # 无标记的旧令牌 / 1.0.13 签发的令牌默认为 False，列检查仍会拦住默认口令账号。
    request.state.pwd_default = bool(payload.get("pwd_default"))
    try: uid=int(payload["sub"])
    except (TypeError, ValueError): return None
    user=db.get(User, uid)
    if user and user.is_active:
        audit_context.note(user_id=user.id)
        return user
    return None

def get_current_user(request: Request, user: Optional[User] = Depends(get_current_user_optional)) -> User:
    if user is None:
        if getattr(request.state, "csrf_failed", False):
            raise HTTPException(status_code=status.HTTP_403_FORBIDDEN, detail="csrf_failed")
        raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Not authenticated", headers={"WWW-Authenticate":"Bearer"})
    # 测试账号只能从本机用（复测报告：HOST 配置项不等于真实绑定地址，Docker / 手工 --host 0.0.0.0 时会漏）。
    # 只在测试模式开着、且该账号仍是"密码=用户名"时生效；改过密码的同名真实账号不受影响。
    from app.services.test_guard import test_account_allowed
    if _is_weak_test_account(user) and not test_account_allowed(request, user.username):
        raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Not authenticated", headers={"WWW-Authenticate":"Bearer"})
    # fix-3 的令牌检查（与全局 enforce_password_change 并存）。
    # 1.0.14 修复：不再按令牌里的 pwd_default 快照拦人——令牌是签发时的快照，
    # 改密后旧令牌（15~60 分钟有效期内）还带着它，会把已改过密码的账号继续拦
    # 在业务接口外。只按新鲜判定 user_must_change_password（数据库列 + 当前口令
    # 哈希现算）拦：默认口令账号的新鲜判定恒为真，照样拦得住；令牌标记只留在
    # 登录/刷新响应里给前端弹改密窗用。
    # Security report H-01: the forced-change gate is unconditional now — the
    # old DEV_ADMIN_FORCE_PASSWORD_CHANGE=false opt-out has been removed.
    if (user_must_change_password(user)
            and not _is_pwchange_allowed(request.url.path, request.method)):
        raise HTTPException(status_code=status.HTTP_403_FORBIDDEN, detail=PASSWORD_CHANGE_REQUIRED)
    return user

TEST_ADMIN_USERNAME = "admin"
TEST_ADMIN_PASSWORD = TEST_ADMIN_USERNAME   # 测试默认口令与用户名相同：admin / admin


def _is_weak_test_account(user: User) -> bool:
    """测试模式开着，且这是"密码=用户名"的测试账号。bcrypt 校验只对 5 个固定用户名做，其余账号零开销。"""
    from app.services.test_guard import TEST_USERNAMES
    return (settings.test_admin_active and user is not None and user.username in TEST_USERNAMES
            and verify_password(user.username, user.hashed_password))


def is_test_admin(user: User) -> bool:
    """测试环境默认账号（TEST_ADMIN_DEFAULT，仅本机 + 非生产）：用户名 admin 且口令确实是 admin。"""
    return (settings.test_admin_active and user is not None and user.username == TEST_ADMIN_USERNAME
            and verify_password(TEST_ADMIN_PASSWORD, user.hashed_password))


def user_must_change_password(user: User) -> bool:
    """这个账号是否必须先改密码才能用其他功能（登录 / 刷新 / /auth/me 与服务端拦截共用同一判定）。

    两条来源取“或”：
      * 存着的标志：用初始口令建账号时打上（见 _bootstrap_admin），用户自己改密码后清零；
        别人替他重置密码不会清零——被别人给过密码的账号仍应自己改一次。
      * 现算的检查：开发管理员账号的口令哈希仍是内置默认口令。覆盖老库升级
        的情况——1.0.6 及更早的库没有这一列，管理员又一直没改过默认口令时，
        迁移只会补列（默认 False），没有这一条就漏拦了。
    生产环境下默认账号本就不放行，也不触发。"""
    if is_test_admin(user):            # 补丁 1.0.14-p1：测试环境 admin/admin 不强制改密
        return False
    if getattr(user, "must_change_password", False):
        return True
    if not settings.dev_admin_allowed:
        return False
    return (
        user.username == (settings.DEV_ADMIN_USERNAME.strip() or "admin")
        and any(verify_password(pw, user.hashed_password)
                for pw in (DEFAULT_ADMIN_PASSWORD, *LEGACY_DEFAULT_ADMIN_PASSWORDS))
    )

PASSWORD_CHANGE_REQUIRED = "password_change_required"
# 账号被要求先改密码时，仍然放行的接口（前缀 /api/v1 之后的路径 -> 允许的方法）。
# 1.0.13 的清单是 fix-3 清单（/auth/me、/auth/change-password、/auth/logout、/auth/refresh）
# 的超集，另加 /auth/login 与 /auth/ui-state；两套机制共用同一份清单。
# 1.0.14 修复：按方法区分——旧代码只看路径，PATCH /auth/me（改姓名/邮箱）
# 也被放行，等于被强制改密的账号还能改资料。/auth/me 只放行 GET。
_PWCHANGE_ALLOWED = {
    "/auth/me": {"GET"},
    "/auth/change-password": {"POST"},
    "/auth/logout": {"POST"},
    "/auth/refresh": {"POST"},
    "/auth/login": {"POST"},
    "/auth/ui-state": {"POST"},
    "/auth/test-mode": {"GET"},
    # 安全报告 H-03：ingest 只认网关密钥（X-Gateway-Key），根本不认用户令牌，
    # 所以改密门禁不能在这里看 Bearer——否则一个被标记改密的账号的旧令牌
    # 附在推送请求上会先被 403，网关密钥反而进不来。放行与否与改密无关。
    "/communication/ingest": {"POST"},
}
# fix-3 的同名常量别名（原值为大写长句；1.0.14 统一用小写 password_change_required 作唯一 API 契约）
PASSWORD_CHANGE_ALLOWED_PATHS = tuple(_PWCHANGE_ALLOWED)


def _is_pwchange_allowed(path: str, method: str = "GET") -> bool:
    """改密码相关接口是否放行：去掉 /api/v1 前缀后与 _PWCHANGE_ALLOWED 比对（含方法）。"""
    if not path.startswith("/api/"):
        return True
    tail = path.split("/api/", 1)[1]
    tail = "/" + tail.split("/", 1)[1] if "/" in tail else "/"      # 去掉版本段 v1
    allowed = _PWCHANGE_ALLOWED.get(tail.rstrip("/"))
    return allowed is not None and method.upper() in allowed


def enforce_password_change(request: Request, user: Optional[User] = Depends(get_current_user_optional)) -> None:
    """全局依赖：默认口令账号必须先改密码，否则除 _PWCHANGE_ALLOWED 外的 /api 接口一律 403。
    服务端强制，不只靠前端界面拦。get_current_user_optional 在一次请求里有缓存，不会多查一次库。

    判定只用新鲜的 user_must_change_password（数据库列，或现算的默认口令哈希）：
    1.0.14 修复——旧代码还 OR 了令牌里的 pwd_default 快照，改密后旧令牌在有效期内
    会继续拦人（见 get_current_user）。令牌标记不再参与拦截，只留在登录/刷新
    响应里给前端弹改密窗。重置密码等只置列的场景下，列检查单独拦住。
    """
    if user is None:
        return
    if not user_must_change_password(user):
        return
    if _is_pwchange_allowed(request.url.path, request.method):
        return
    raise HTTPException(status_code=403, detail=PASSWORD_CHANGE_REQUIRED)

def get_current_superuser(user: User = Depends(get_current_user)) -> User:
    if not user.is_superuser: raise HTTPException(status_code=403, detail="Superuser required")
    return user

def has_permission(db: Session, user: User, code: str) -> bool:
    if user.is_superuser: return True
    stmt=(select(Permission.id).join(RolePermission, RolePermission.permission_id==Permission.id)
          .join(UserRole, UserRole.role_id==RolePermission.role_id)
          .where(UserRole.user_id==user.id, Permission.code==code))
    return db.execute(stmt).first() is not None

def require_permission(code: str):
    def dependency(db: Session=Depends(get_db), user: User=Depends(get_current_user)) -> User:
        if not has_permission(db,user,code):
            raise HTTPException(status_code=403, detail=f"Permission required: {code}")
        return user
    # tools/security_audit.py 的路由门靠依赖名识别权限校验；闭包默认名
    # "dependency" 看不出来，改成带码的名字（不影响 FastAPI 行为）。
    dependency.__name__ = f"require_permission[{code}]"
    return dependency

__all__=["get_db","get_current_user","user_must_change_password","enforce_password_change","PASSWORD_CHANGE_REQUIRED","get_current_user_optional","get_current_superuser","has_permission","require_permission"]
