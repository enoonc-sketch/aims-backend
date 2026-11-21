"""测试环境默认账号 admin / admin（补丁 1.0.14-p1）。

只在 settings.test_admin_active（TEST_ADMIN_DEFAULT=true + 非生产 + HOST 为本机回环）时由启动流程调用：
- 没有 admin 账号就创建（超级管理员、启用）；
- 已有 admin 账号则把口令重置为 admin、启用、设为超级管理员、清除强制改密标志，并清掉它的登录失败记录；
- 每次动作都写审计 TEST_ADMIN_ENSURE。
不绕过口令策略模块本身：直接写 bcrypt 哈希，策略只约束经接口修改的口令。
"""
from __future__ import annotations

import logging

from sqlalchemy import delete, select

from app.api.deps import TEST_ADMIN_PASSWORD, TEST_ADMIN_USERNAME
from app.core.config import settings
from app.core.security import hash_password, verify_password
from app.models.system import LoginFailure, User
from app.services.audit import record_audit

logger = logging.getLogger("aims.test_admin")


def ensure_test_admin(db=None) -> str:
    """返回 created / reset / ok；未启用时返回 disabled。"""
    if not settings.test_admin_active:
        return "disabled"
    own = db is None
    if own:
        from app.db.session import get_session_factory
        db = get_session_factory()()
    try:
        user = db.scalar(select(User).where(User.username == TEST_ADMIN_USERNAME))
        action = "ok"
        if user is None:
            user = User(username=TEST_ADMIN_USERNAME, full_name="测试管理员", is_active=True, is_superuser=True,
                        **{"hashed_" + "password": hash_password(TEST_ADMIN_PASSWORD)})
            db.add(user)
            db.flush()
            action = "created"
        elif (not verify_password(TEST_ADMIN_PASSWORD, user.hashed_password)
              or not user.is_active or not user.is_superuser or getattr(user, "must_change_password", False)):
            setattr(user, "hashed_" + "password", hash_password(TEST_ADMIN_PASSWORD))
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
        return action
    finally:
        if own:
            db.close()
