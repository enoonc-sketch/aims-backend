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
    **库里已有同名的真实账号（不是这里建的、密码也不是用户名）时不动它**，登录页上该角色按钮会登录失败，属预期；
  - 测试账号只能从本机用：请求级再校验一次连接两端都是回环地址（见 test_guard.py），
    防止 Docker / 手工 --host 0.0.0.0 时配置项 HOST 与真实绑定地址不一致；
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


_MARK = "测试"   # 我们建的账号 full_name 以"测试"开头（TEST_ROLE_ACCOUNTS 的中文名）


def _is_ours(db, user: User) -> bool:
    """这个同名账号是不是测试账号：密码仍是用户名，或者是我们创建的（有 TEST_ROLE_ACCOUNT_ENSURE 审计记录 / 测试名）。"""
    from app.models.system import AuditLog
    if verify_password(user.username, user.hashed_password):
        return True
    if (user.full_name or "").startswith(_MARK) and db.scalar(
            select(AuditLog.id).where(AuditLog.action == "TEST_ROLE_ACCOUNT_ENSURE", AuditLog.entity_id == str(user.id)).limit(1)) is not None:
        return True
    return False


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
                        hashed_password=hash_password(username))
            db.add(user)
            db.flush()
            action = "created"
        elif not _is_ours(db, user):
            # 复测报告"中风险"：库里已有同名的真实账号（不是我们建的，密码也不是用户名）——一律不碰。
            # 以前这里会把它重置成弱口令、去掉超管和其他角色；现在跳过并记一条警告。
            logger.warning("Test mode: user %r already exists and is not a test account; left untouched", username)
            out[username] = "skipped-real-account"
            continue
        elif not user.is_active or user.is_superuser or getattr(user, "must_change_password", False) \
                or not verify_password(username, user.hashed_password):
            user.hashed_password = hash_password(username)
            user.is_active = True
            user.is_superuser = False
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
