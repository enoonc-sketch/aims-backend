"""Shared FastAPI dependencies."""
from typing import Optional
from fastapi import Depends, HTTPException, Request, status
from fastapi.security import HTTPAuthorizationCredentials, HTTPBearer
from sqlalchemy import select
from sqlalchemy.orm import Session
from app.core import audit_context
from app.core.security import decode_access_token
from app.db.session import get_db
from app.models.system import User, UserRole, Role, RolePermission, Permission

security_scheme = HTTPBearer(auto_error=False)

# 令牌带 pwd_default（仍在用默认口令 admin/admin）时，只放行这几个接口，其余一律 403。
PASSWORD_CHANGE_ALLOWED_PATHS = ("/auth/me", "/auth/change-password", "/auth/logout", "/auth/refresh")
PASSWORD_CHANGE_REQUIRED = "PASSWORD_CHANGE_REQUIRED: this account still uses the default password; change it first."


def get_current_user_optional(request: Request, db: Session = Depends(get_db), creds: Optional[HTTPAuthorizationCredentials] = Depends(security_scheme)) -> Optional[User]:
    if creds is None or not creds.credentials: return None
    payload = decode_access_token(creds.credentials)
    if not payload or "sub" not in payload: return None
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
        raise HTTPException(status_code=status.HTTP_401_UNAUTHORIZED, detail="Not authenticated", headers={"WWW-Authenticate":"Bearer"})
    if getattr(request.state, "pwd_default", False) and not request.url.path.endswith(PASSWORD_CHANGE_ALLOWED_PATHS):
        raise HTTPException(status_code=status.HTTP_403_FORBIDDEN, detail=PASSWORD_CHANGE_REQUIRED)
    return user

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
    return dependency

__all__=["get_db","get_current_user","get_current_user_optional","get_current_superuser","has_permission","require_permission"]
