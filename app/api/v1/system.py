"""System API — users, roles, settings, audit logs (read-focused).

阶段 F 拆分：业务逻辑下沉到 app/services/system/（accounts / config_service /
network_service / audit_query_service / status_service），本文件只保留路由
声明（路径、权限依赖、参数校验）与委托调用。端点路径与行为不变。
"""
from typing import Optional

from datetime import datetime

from fastapi import APIRouter, Depends, Query, Request, Response, status
from sqlalchemy.orm import Session

from app.api.deps import get_current_superuser, get_current_user, get_db, require_permission
from app.api.pagination import LimitQuery, SkipQuery
from app.models.system import User
from app.schemas.auth import (
    PermissionOut,
    RoleCreate,
    RolePermissionsOut,
    RolePermissionsUpdate,
    UserRolesUpdate,
    RoleOut,
    SystemSettingOut,
    SystemSettingUpdate,
    UserCreate,
    UserOut,
    UserUpdate,
)
from app.services.system import accounts as _accounts
from app.services.system import audit_query_service as _audit_q
from app.services.system import config_service as _config
from app.services.system import network_service as _network
from app.services.system import status_service as _status

router = APIRouter(prefix="/system", tags=["System"])

# 与 status_service 共享同一缓存 dict（测试可预置/清空）；_LLAMA_ENGINE_INFO
# 在 components 请求后同步回本模块（服务层负责进程级缓存）。
_DIR_SIZE_CACHE = _status._DIR_SIZE_CACHE
_LLAMA_ENGINE_INFO = None


@router.get("/modules")
def read_modules():
    """前端据此隐藏被关闭的功能入口（DISABLED_MODULES）。"""
    from app.core import modules

    return {"disabled": sorted(modules.disabled()), "hidden_pages": modules.hidden_pages()}


# ---------- Users ----------
@router.get("/users", response_model=list[UserOut])
def list_users(
    db: Session = Depends(get_db),
    _: User = Depends(get_current_superuser),
    skip: int = SkipQuery,
    limit: int = LimitQuery(100),
):
    return _accounts.list_users(db, skip=skip, limit=limit)


@router.post("/users", response_model=UserOut, status_code=201)
def create_user(
    payload: UserCreate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    return _accounts.create_user(payload, request, db, actor)


@router.patch("/users/{user_id}", response_model=UserOut)
def update_user(
    user_id: int,
    payload: UserUpdate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    return _accounts.update_user(user_id, payload, request, db, actor)


@router.put("/users/{user_id}/roles", response_model=UserOut)
def set_user_roles(
    user_id: int,
    payload: UserRolesUpdate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    """给账号分配角色（整体替换）。"""
    return _accounts.set_user_roles(user_id, payload, request, db, actor)


@router.delete("/users/{user_id}", status_code=status.HTTP_204_NO_CONTENT)
def delete_user(
    user_id: int,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    """删除账号。不能删自己，也不能删掉最后一个超级管理员（否则无人可管）。"""
    return _accounts.delete_user(user_id, request, db, actor)


# ---------- Roles ----------
@router.get("/roles", response_model=list[RoleOut])
def list_roles(db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    return _accounts.list_roles(db)


@router.get("/permissions", response_model=list[PermissionOut])
def list_permissions(db: Session = Depends(get_db), _: User = Depends(get_current_superuser)):
    return _accounts.list_permissions(db)


@router.get("/role-permissions", response_model=list[RolePermissionsOut])
def list_role_permissions(db: Session = Depends(get_db), _: User = Depends(get_current_superuser)):
    return _accounts.list_role_permissions(db)


@router.put("/roles/{role_id}/permissions", response_model=RolePermissionsOut)
def set_role_permissions(
    role_id: int,
    payload: RolePermissionsUpdate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    """整体替换某个角色的权限集合。admin 角色恒为全部权限，不可改。"""
    return _accounts.set_role_permissions(role_id, payload, request, db, actor)


@router.post("/roles", response_model=RoleOut, status_code=201)
def create_role(
    payload: RoleCreate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    """新建自定义角色。code 只允许小写字母、数字、下划线；新建角色初始没有任何权限，
    建完后在权限设置里勾选。"""
    return _accounts.create_role(payload, request, db, actor)


@router.delete("/roles/{role_id}", status_code=status.HTTP_204_NO_CONTENT)
def delete_role(
    role_id: int,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    """删除自定义角色。内置 admin 角色不可删；还有账号在用的角色不可删（先把账号移走）。"""
    return _accounts.delete_role(role_id, request, db, actor)


# ---------- Settings ----------
@router.get("/settings", response_model=list[SystemSettingOut])
def list_settings(db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    return _config.list_settings(db)


@router.get("/settings/{key}", response_model=SystemSettingOut)
def get_setting(key: str, db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    return _config.get_setting(key, db)


@router.put("/settings/{key}", response_model=SystemSettingOut)
def upsert_setting(
    key: str,
    payload: SystemSettingUpdate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    return _config.upsert_setting(key, payload, request, db, actor)


# ---------- Advanced settings（补丁 1.0.14-p1）----------
@router.get("/advanced")
def get_advanced_settings(db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    return _config.adv_snapshot(db)


@router.put("/advanced")
def put_advanced_settings(payload: dict, request: Request, db: Session = Depends(get_db),
                          actor: User = Depends(get_current_superuser)):
    from fastapi import HTTPException

    values = payload.get("values") if isinstance(payload.get("values"), dict) else payload
    if not isinstance(values, dict) or len(values) > 200:
        raise HTTPException(status_code=422, detail="请求体应为 {key: value} 或 {values: {key: value}}")
    return _config.adv_apply(db, values, actor, request, "SETTINGS_ADVANCED_UPDATE")


@router.post("/advanced/reset")
def reset_advanced_settings(payload: dict, request: Request, db: Session = Depends(get_db),
                            actor: User = Depends(get_current_superuser)):
    """恢复默认值：删除对应行（消费方读不到行即用默认值）。keys 为空 = 全部登记项。"""
    return _config.reset_advanced_settings(payload, request, db, actor)


@router.get("/advanced/export")
def export_advanced_settings(db: Session = Depends(get_db), _: User = Depends(get_current_superuser)):
    """导出全部登记项的生效值（含默认值），可在另一台 AIMS 上导入。"""
    return _config.export_advanced_settings(db)


@router.post("/advanced/import")
def import_advanced_settings(payload: dict, request: Request, db: Session = Depends(get_db),
                             actor: User = Depends(get_current_superuser),
                             dry_run: bool = Query(False)):
    return _config.import_advanced_settings(payload, request, db, actor, dry_run=dry_run)


@router.post("/advanced/retention/preview")
def retention_preview(payload: dict | None = None, db: Session = Depends(get_db),
                      _: User = Depends(get_current_superuser)):
    """只统计不删除。payload 可带拟修改的保留天数 {key: days}，预览改短后的后果。"""
    return _config.retention_preview(payload, db)


@router.post("/advanced/retention/run")
def retention_run(request: Request, confirm: bool = Query(False), db: Session = Depends(get_db),
                  actor: User = Depends(get_current_superuser)):
    """立即按当前保留天数执行一次清理（与每日任务相同）。必须带 ?confirm=true。"""
    return _config.retention_run(request, confirm, db, actor)


# ---------- 系统安全检测（补丁 1.0.14-p1）----------
@router.post("/security-check")
def run_security_check(request: Request, db: Session = Depends(get_db),
                       actor: User = Depends(get_current_superuser)):
    """在服务内部检查当前安全状态（只读）。仅超管；每次检测记审计（只记分数与失败项名称）。"""
    return _config.run_security_check(request, db, actor)


# ---------- 网络配置（补丁 1.0.14-p1）----------
@router.get("/network")
def get_network_config(_: User = Depends(get_current_superuser)):
    return _network.get_network_config()


@router.put("/network")
def put_network_config(payload: dict, request: Request, db: Session = Depends(get_db),
                       actor: User = Depends(get_current_superuser)):
    return _network.put_network_config(payload, request, db, actor)


@router.post("/network/test")
def test_network(payload: dict | None = None, request: Request = None, db: Session = Depends(get_db),
                 actor: User = Depends(get_current_superuser)):
    """网络诊断：本机端口、网卡、DNS、代理可达；可选 target=主机:端口（只做 TCP 握手）。
    target 走与通讯测试同一套校验：已登记的网关/TAG 地址、本机、公网地址才允许，防止被当成内网端口扫描器。"""
    return _network.test_network(payload, request, db, actor)


@router.post("/network/dns")
def network_dns(payload: dict, _: User = Depends(get_current_superuser)):
    """网络检测工具：DNS 查询（只解析，不连接）。"""
    return _network.network_dns(payload)


@router.post("/network/gateways")
def network_check_gateways(request: Request, db: Session = Depends(get_db),
                           actor: User = Depends(get_current_superuser)):
    """网络检测工具：并发检测全部已登记网关的连通性（TCP 握手，每个最多 2 秒，最多 200 个）。
    目标只来自网关表，不接受任意地址，不构成端口扫描面。"""
    return _network.network_check_gateways(request, db, actor)


# ---------- Audit logs (read-only) ----------
@router.get("/audit-logs")
def list_audit_logs(
    db: Session = Depends(get_db),
    _: User = Depends(get_current_superuser),
    skip: int = SkipQuery,
    limit: int = LimitQuery(50),
    action: Optional[str] = Query(None, max_length=100, description="Exact action, e.g. AUTH_LOGIN_FAILED"),
    user_id: Optional[int] = Query(None),
):
    return _audit_q.list_audit_logs(db, skip=skip, limit=limit, action=action, user_id=user_id)


# ---------- 审计导出（P0，1.0.13）----------
@router.get("/audit/export")
def export_audit_logs(
    db: Session = Depends(get_db),
    _: User = Depends(require_permission("audit.export")),
    format: str = Query("json", pattern="^(json|csv)$", description="json 或 csv"),
    start: Optional[datetime] = Query(None, description="只导出此时间（含）之后的记录"),
    end: Optional[datetime] = Query(None, description="只导出此时间（含）之前的记录"),
    action: Optional[str] = Query(None, max_length=100, description="按动作过滤，如 AUTH_LOGIN_FAILED"),
    user_id: Optional[int] = Query(None),
    limit: int = Query(1000, ge=1, le=10000),
):
    """导出审计日志（只读导出，不提供改/删审计的接口）。"""
    return _audit_q.export_audit_logs(db, format=format, start=start, end=end,
                                      action=action, user_id=user_id, limit=limit)


# ---------- 统一后台组件清单 ----------
@router.get("/components")
def list_components(db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    result = _status.list_components(db)
    globals()["_LLAMA_ENGINE_INFO"] = _status._LLAMA_ENGINE_INFO
    return result


# ---------- 运行指标（总方案 8 章"指标导出"）----------
@router.get("/metrics")
def runtime_metrics(
    db: Session = Depends(get_db),
    _: User = Depends(get_current_superuser),
    format: str = Query("json", pattern="^(json|prometheus)$",
                        description="json: 结构化快照；prometheus: 文本抓取格式"),
):
    """当前进程的运行指标快照 / Prometheus 抓取端点。仅超管可读。"""
    return _status.runtime_metrics(db, format=format)
