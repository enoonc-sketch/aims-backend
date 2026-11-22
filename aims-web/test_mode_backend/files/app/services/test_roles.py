"""测试环境的多角色账号（TEST_ADMIN_DEFAULT 的扩展）。

和 admin/admin 同一套前提：只有 settings.test_admin_active（TEST_ADMIN_DEFAULT=true + 非生产 + HOST 为本机回环）时才创建。
用户名和密码相同，方便测试不同角色看到的菜单和按钮：

    账号 / 密码              角色            能做什么（见 init_db._ROLE_OPERATION_PERMS）
    operator / operator      operator        只读 + 确认报警
    maintainer / maintainer  maintainer      + 解决报警、标定、工单与维修记录
    engineer / engineer      engineer        几乎全部业务写操作（不含删数据、导审计、模型管理）
    viewer / viewer          viewer          只读

安全：
  - 测试模式开着时：账号存在、启用、密码 = 用户名、不要求改密；
  - 测试模式关掉后（每次启动都会检查）：仍在用“密码 = 用户名”的这几个账号会被**停用**，会话吊销，记审计。
    免得测试库直接拿去当正式库时留下弱口令账号。改过密码的同名账号不受影响。
"""
from __future__ import annotations

import logging
from datetime import datetime, timezone

from sqlalchemy import delete, select

from app.core.config import settings
from app.core.security import hash_password, verify_password
from app.models.system import LoginFailure, Role, User, UserRole
from app.services.audit import record_audit

logger = logging.getLogger("aims.test_admin")

# (用户名, 角色代码, 中文名)；密码 = 用户名
TEST_ROLE_ACCOUNTS: tuple[tuple[str, str, str], ...] = (
    ("operator", "operator", "测试操作员"),
    ("maintainer", "maintainer", "测试维护员"),
    ("engineer", "engineer", "测试工程师"),
    ("viewer", "viewer", "测试只读用户"),
)


def public_list() -> list[dict]:
    """给 /auth/test-mode 用：只有用户名和角色，没有密码。"""
    return [{"username": u, "role": r, "name": n} for u, r, n in TEST_ROLE_ACCOUNTS]


def _session(db):
    if db is not None:
        return db, False
    from app.db.session import get_session_factory
    return get_session_factory()(), True


def ensure_test_role_accounts(db=None) -> dict[str, str]:
    """测试模式开：创建 / 重置；关：停用仍是弱口令的。返回 {用户名: 动作}。"""
    db, own = _session(db)
    try:
        return _enable(db) if settings.test_admin_active else _disable_weak(db)
    finally:
        if own:
            db.close()


def _enable(db) -> dict[str, str]:
    out = {}
    for username, role_code, name in TEST_ROLE_ACCOUNTS:
        role = db.scalar(select(Role).where(Role.code == role_code))
        if role is None:                       # 角色还没播种（极旧的库）：跳过而不是报错
            out[username] = "no-role"
            continue
        user = db.scalar(select(User).where(User.username == username))
        action = "ok"
        if user is None:
            user = User(username=username, full_name=name, is_active=True, is_superuser=False,
                        **{"hashed_" + "password": hash_password(username)})
            db.add(user)
            db.flush()
            action = "created"
        elif not verify_password(username, user.hashed_password) or not user.is_active or user.is_superuser \
                or getattr(user, "must_change_password", False):
            setattr(user, "hashed_" + "password", hash_password(username))
            user.is_active = True
            user.is_superuser = False           # 测试角色账号必须是普通账号，否则测不出权限差异
            if hasattr(user, "must_change_password"):
                user.must_change_password = False
            action = "reset"
        # 角色：只保留它自己的那个，确保测到的是这个角色的权限
        db.execute(delete(UserRole).where(UserRole.user_id == user.id, UserRole.role_id != role.id))
        if db.scalar(select(UserRole).where(UserRole.user_id == user.id, UserRole.role_id == role.id)) is None:
            db.add(UserRole(user_id=user.id, role_id=role.id))
            action = action if action != "ok" else "role-fixed"
        db.execute(delete(LoginFailure).where(LoginFailure.username == username))
        if action != "ok":
            record_audit(db, user_id=user.id, action="TEST_ROLE_ACCOUNT_ENSURE", entity="users",
                         entity_id=user.id, detail={"result": action, "role": role_code})
        out[username] = action
    db.commit()
    logger.warning("TEST_ADMIN_DEFAULT is ON: role test accounts %s (password = username, loopback only)", out)
    return out


def _disable_weak(db) -> dict[str, str]:
    from app.services.auth_sessions import revoke_all_for_user

    out = {}
    now = datetime.now(timezone.utc)
    for username, _role, _name in TEST_ROLE_ACCOUNTS:
        user = db.scalar(select(User).where(User.username == username))
        if user is None or not user.is_active or not verify_password(username, user.hashed_password):
            continue
        user.is_active = False
        revoke_all_for_user(db, user.id, now)
        record_audit(db, user_id=None, action="SECURITY_TEST_ACCOUNT_DISABLED", entity="users",
                     entity_id=user.id, detail={"username": username, "reason": "test mode off, password equals username"})
        logger.error("Test account %r still uses password = username while TEST_ADMIN_DEFAULT is off: disabled", username)
        out[username] = "disabled"
    if out:
        db.commit()
    return out
