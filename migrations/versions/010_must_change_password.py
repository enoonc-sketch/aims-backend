"""users.must_change_password：默认口令账号首次登录必须先改密码
Revision ID: 010_must_change_password
"""
from alembic import op
import sqlalchemy as sa

revision = "010_must_change_password"
down_revision = "009_security_hardening"
branch_labels = None
depends_on = None


def _has_column():
    insp = sa.inspect(op.get_bind())
    return insp.has_table("users") and any(c["name"] == "must_change_password" for c in insp.get_columns("users"))


def upgrade():
    # 幂等：001_initial 按当前模型 create_all，全新库已带这一列。
    if not _has_column():
        op.add_column("users", sa.Column("must_change_password", sa.Boolean(), nullable=False,
                                         server_default=sa.false()))
        # 旧库升级：补列的同时把开发管理员先行置位，覆盖“持有旧刷新令牌、升级后
        # 一直没用口令登录过”的窗口（登录栓住见 security.uses_default_password）。
        # 该账号本来就必须改密（默认口令或随机一次性口令）；极少数用 BOOTSTRAP
        # 自定义口令的老库开发管理员会被要求多改一次密码。
        try:
            from app.core.config import settings as _settings

            dev_admin = (_settings.DEV_ADMIN_USERNAME or "").strip() or "admin"
        except Exception:
            dev_admin = "admin"
        op.execute(
            sa.text("UPDATE users SET must_change_password = TRUE WHERE username = :u").bindparams(u=dev_admin)
        )


def downgrade():
    if _has_column():
        op.drop_column("users", "must_change_password")
