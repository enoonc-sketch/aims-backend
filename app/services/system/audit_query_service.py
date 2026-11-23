"""审计日志只读查询与导出（阶段 F：自 app/api/v1/system.py 下沉）。

只提供读与导出，不提供改/删审计的任何入口。行为与拆分前逐字一致。
"""
from __future__ import annotations

from datetime import datetime, timezone
from typing import Optional

from fastapi import Depends, Query, Response
from sqlalchemy import select
from sqlalchemy.orm import Session

from app.api.deps import get_current_superuser, get_db, require_permission
from app.api.pagination import LimitQuery, SkipQuery
from app.models.system import AuditLog, User


def list_audit_logs(
    db: Session = Depends(get_db),
    _: User = Depends(get_current_superuser),
    skip: int = SkipQuery,
    limit: int = LimitQuery(50),
    action: Optional[str] = Query(None, max_length=100, description="Exact action, e.g. AUTH_LOGIN_FAILED"),
    user_id: Optional[int] = Query(None),
):
    stmt = select(AuditLog)
    if action:
        stmt = stmt.where(AuditLog.action == action)
    if user_id is not None:
        stmt = stmt.where(AuditLog.user_id == user_id)
    rows = db.scalars(stmt.order_by(AuditLog.id.desc()).offset(skip).limit(limit)).all()
    return [
        {
            "id": r.id,
            "user_id": r.user_id,
            "action": r.action,
            "entity": r.entity,
            "entity_id": r.entity_id,
            "detail": r.detail,
            "ip_address": r.ip_address,
            "created_at": r.created_at,
        }
        for r in rows
    ]


def export_audit_logs(
    db: Session = Depends(get_db),
    # 管理员 / 审计角色可调：audit.export 权限（admin 与 auditor 角色默认有，
    # 超管恒有；普通操作员 / 维护员 / 查看者调了返回 403）。
    _: User = Depends(require_permission("audit.export")),
    format: str = Query("json", pattern="^(json|csv)$", description="json 或 csv"),
    start: Optional[datetime] = Query(None, description="只导出此时间（含）之后的记录"),
    end: Optional[datetime] = Query(None, description="只导出此时间（含）之前的记录"),
    action: Optional[str] = Query(None, max_length=100, description="按动作过滤，如 AUTH_LOGIN_FAILED"),
    user_id: Optional[int] = Query(None),
    limit: int = Query(1000, ge=1, le=10000),
):
    """导出审计日志（只读导出，不提供改/删审计的接口）。

    JSON 返回含 `retention_days`（当前保留期，见 system_settings 的
    audit_log_retention_days，默认 730 天，到期由每日保留任务自动清理）；
    CSV 返回同内容表格，文件名带导出时间。时间范围用 start/end 过滤。
    """
    import csv as _csv
    import io as _io
    import json as _json

    from app.services.retention import get_retention_days

    stmt = select(AuditLog)
    if action:
        stmt = stmt.where(AuditLog.action == action)
    if user_id is not None:
        stmt = stmt.where(AuditLog.user_id == user_id)
    if start is not None:
        stmt = stmt.where(AuditLog.created_at >= start)
    if end is not None:
        stmt = stmt.where(AuditLog.created_at <= end)
    rows = db.scalars(stmt.order_by(AuditLog.id.desc()).limit(limit)).all()
    retention_days = get_retention_days(db, "audit_log_retention_days")
    exported_at = datetime.now(timezone.utc)
    items = [
        {
            "id": r.id,
            "user_id": r.user_id,
            "action": r.action,
            "entity": r.entity,
            "entity_id": r.entity_id,
            "detail": r.detail,
            "ip_address": r.ip_address,
            "created_at": r.created_at,
        }
        for r in rows
    ]
    if format == "csv":
        buf = _io.StringIO()
        w = _csv.writer(buf)
        w.writerow(["id", "created_at", "user_id", "action", "entity", "entity_id", "ip_address", "detail"])
        for it in items:
            w.writerow([it["id"], it["created_at"], it["user_id"], it["action"], it["entity"],
                        it["entity_id"], it["ip_address"],
                        _json.dumps(it["detail"], ensure_ascii=False) if it["detail"] is not None else ""])
        fname = "aims-audit-export-" + exported_at.strftime("%Y%m%d-%H%M%S") + ".csv"
        return Response(content=buf.getvalue(), media_type="text/csv",
                        headers={"Content-Disposition": f'attachment; filename="{fname}"'})
    return {
        "retention_days": retention_days,
        "exported_at": exported_at,
        "count": len(items),
        "filters": {"action": action, "user_id": user_id,
                    "start": start.isoformat() if start else None,
                    "end": end.isoformat() if end else None},
        "rows": items,
    }
