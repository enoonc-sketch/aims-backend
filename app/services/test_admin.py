"""测试环境默认账号 admin / admin（补丁 1.0.14-p1）。

TEST_ADMIN_DEFAULT=true 且非 production、本机回环时（见
``settings.test_admin_active``），启动时确保存在 admin / admin 超级管理员，
页面“功能测试”默认账号可直接登录，且该账号不被强制改密（豁免在
deps.user_must_change_password / security.uses_default_password 里同口径）。

main.py 只在 test_admin_active 时调用本函数；这里再自检一次，任何其它
环境下都是 no-op，绝不在生产或非回环部署里种下已知口令账号。
"""
from __future__ import annotations

import logging

from sqlalchemy import select

from app.core.config import settings

logger = logging.getLogger("aims.test_admin")

TEST_ADMIN_PASSWORD = "admin"  # p1 测试默认账号口令（仅 test_admin_active 时生效）


def ensure_test_admin() -> None:
    """Idempotently ensure the p1 test admin (admin/admin, superuser)."""
    if not settings.test_admin_active:
        return
    from app.core.security import hash_password, verify_password
    from app.db.session import get_session_factory
    from app.models.system import Role, User, UserRole

    username = settings.DEV_ADMIN_USERNAME.strip() or "admin"
    SessionLocal = get_session_factory()
    db = SessionLocal()
    try:
        user = db.scalar(select(User).where(User.username == username))
        if user is None:
            user = User(
                username=username,
                hashed_password=hash_password(TEST_ADMIN_PASSWORD),
                full_name="Test Administrator",
                is_superuser=True,
                is_active=True,
                must_change_password=False,
            )
            db.add(user)
            db.flush()
            role = db.scalar(select(Role).where(Role.code == "admin"))
            if role is not None:
                db.add(UserRole(user_id=user.id, role_id=role.id))
            logger.warning("Test admin %r ensured (TEST_ADMIN_DEFAULT, loopback only)", username)
        else:
            # 已有账号：只补齐测试账号应有的属性，不重置人家已经改过的口令
            # 之外的任何东西——但口令若已不是 admin，测试账号就名不副实，
            # p1 的意图是“默认账号即可直接登录”，故恢复为 admin 并清强制改密。
            if not verify_password(TEST_ADMIN_PASSWORD, user.hashed_password):
                user.hashed_password = hash_password(TEST_ADMIN_PASSWORD)
            user.is_superuser = True
            user.is_active = True
            user.must_change_password = False
        db.commit()
    finally:
        db.close()
