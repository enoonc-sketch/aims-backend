"""测试环境默认账号 admin / admin（补丁 1.0.14-p1；1.2 起：同名真实账号不改）。

只在 settings.test_admin_active（TEST_ADMIN_DEFAULT=true + 非生产 + HOST 为本机回环）时由启动流程调用：
- 没有 admin 账号就创建（超级管理员、启用）；
- 已有 admin 账号且**确认是测试账号**时，把口令重置为 admin、启用、设为超管、清强制改密和登录失败记录；
- 已有 admin 账号但**是真实账号**（有人设过自己的密码）时一律不动，返回 skipped-real-account，
  登录页也不再显示 admin 的“测试登录”按钮；
- 每次动作都写审计 TEST_ADMIN_ENSURE（跳过时写 TEST_ADMIN_SKIPPED_REAL_ACCOUNT）。

“是测试账号”的判定（满足任一条）：
  1. 口令仍是 admin；
  2. 是本模块建的（有 TEST_ADMIN_ENSURE created 审计），之后没人通过接口 / CLI 改过它的密码；
  3. 是首次启动随机生成的首个管理员，从没改过密码（must_change_password 仍为真、无改密审计）
     ——新的测试库里 _bootstrap_admin 先跑，这一条保证测试模式在空库上照样能用；
  4. 口令仍是旧版公开默认口令 admin123（老开发库）。
其余情况（自己改过密码的管理员、CLI 重置过的、注入 BOOTSTRAP_ADMIN_* 建的）都算真实账号。
"""
from __future__ import annotations

import logging

from sqlalchemy import delete, select

from app.api.deps import TEST_ADMIN_PASSWORD, TEST_ADMIN_USERNAME
from app.core.config import settings
from app.core.security import hash_password, verify_password
from app.models.system import AuditLog, LoginFailure, User
from app.services.audit import record_audit

logger = logging.getLogger("aims.test_admin")

# 改过密码的审计动作：出现任一条，就说明有人认领了这个账号
_PASSWORD_SET_ACTIONS = ("AUTH_PASSWORD_CHANGE", "CLI_RESET_PASSWORD")
_LEGACY_DEV_PASSWORDS = ("admin123",)

# 最近一次 ensure_test_admin 的结果；/auth/test-mode 用它决定是否列出 admin（避免每次请求都算 bcrypt）
LAST_RESULT: str = "disabled"


def _has_audit(db, user_id: int, actions, result: str | None = None) -> bool:
    rows = db.scalars(select(AuditLog).where(AuditLog.entity_id == str(user_id),
                                             AuditLog.action.in_(tuple(actions)))).all()
    if result is None:
        return bool(rows)
    return any((r.detail or {}).get("result") == result for r in rows)


def is_test_owned(db, user: User) -> bool:
    if verify_password(TEST_ADMIN_PASSWORD, user.hashed_password):
        return True
    claimed = _has_audit(db, user.id, _PASSWORD_SET_ACTIONS)
    if claimed:
        return False
    if _has_audit(db, user.id, ("TEST_ADMIN_ENSURE",), result="created"):
        return True
    if getattr(user, "must_change_password", False):
        return True          # 首个管理员，随机初始口令从没改过
    return any(verify_password(p, user.hashed_password) for p in _LEGACY_DEV_PASSWORDS)


def ensure_test_admin(db=None) -> str:
    """返回 created / reset / ok / skipped-real-account；未启用时返回 disabled。"""
    global LAST_RESULT
    if not settings.test_admin_active:
        LAST_RESULT = "disabled"
        return LAST_RESULT
    own = db is None
    if own:
        from app.db.session import get_session_factory
        db = get_session_factory()()
    try:
        user = db.scalar(select(User).where(User.username == TEST_ADMIN_USERNAME))
        action = "ok"
        if user is None:
            user = User(username=TEST_ADMIN_USERNAME, full_name="测试管理员", is_active=True, is_superuser=True,
                        hashed_password=hash_password(TEST_ADMIN_PASSWORD))
            db.add(user)
            db.flush()
            action = "created"
        elif not is_test_owned(db, user):
            logger.warning("Test mode: user %r is a real account (password set by its owner); left untouched. "
                           "Use a fresh test database to get admin/admin.", TEST_ADMIN_USERNAME)
            if not _has_audit(db, user.id, ("TEST_ADMIN_SKIPPED_REAL_ACCOUNT",)):
                record_audit(db, user_id=None, action="TEST_ADMIN_SKIPPED_REAL_ACCOUNT", entity="users",
                             entity_id=user.id, detail={"result": "skipped-real-account"})
                db.commit()
            LAST_RESULT = "skipped-real-account"
            return LAST_RESULT
        elif (not verify_password(TEST_ADMIN_PASSWORD, user.hashed_password)
              or not user.is_active or not user.is_superuser or getattr(user, "must_change_password", False)):
            user.hashed_password = hash_password(TEST_ADMIN_PASSWORD)
            user.is_active = True
            user.is_superuser = True
            if hasattr(user, "must_change_password"):
                user.must_change_password = False
            action = "reset"
        db.execute(delete(LoginFailure).where(LoginFailure.username == TEST_ADMIN_USERNAME))
        if action != "ok":
            record_audit(db, user_id=user.id, action="TEST_ADMIN_ENSURE", entity="users",
                         entity_id=user.id, detail={"result": action})
        db.commit()
        logger.warning("TEST_ADMIN_DEFAULT is ON: account admin/admin %s (loopback, non-production only)", action)
        LAST_RESULT = action
        return action
    finally:
        if own:
            db.close()
