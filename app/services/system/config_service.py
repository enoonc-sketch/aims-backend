"""系统设置与高级设置业务逻辑（阶段 F：自 app/api/v1/system.py 下沉）。

含普通 settings、高级设置（settings_registry 登记项）的快照/批量写/重置/
导出/导入、保留清理预览与执行、安全自检。行为与拆分前逐字一致。
"""
from __future__ import annotations

from datetime import datetime, timezone

from fastapi import Depends, HTTPException, Query, Request, Response
from sqlalchemy import select
from sqlalchemy.orm import Session

from app.api.deps import get_current_superuser, get_current_user, get_db
from app.models.system import SystemSetting, User
from app.schemas.auth import SystemSettingUpdate
from app.services.audit import record_audit


def list_settings(db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    return db.scalars(select(SystemSetting)).all()


def get_setting(key: str, db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    row = db.scalar(select(SystemSetting).where(SystemSetting.key == key))
    if not row:
        raise HTTPException(status_code=404, detail="Setting not found")
    return row


def upsert_setting(
    key: str,
    payload: SystemSettingUpdate,
    request: Request,
    db: Session = Depends(get_db),
    actor: User = Depends(get_current_superuser),
):
    # 补丁 1.0.14-p1：已登记的设置项按类型/范围校验并规范化，不再把非法值存进去
    from app.services import settings_registry as _reg

    if payload.value is not None:
        try:
            payload.value = _reg.validate(key, payload.value)
        except _reg.SettingError as e:
            raise HTTPException(status_code=422, detail=f"设置值不合法：{e.msg}")
    row = db.scalar(select(SystemSetting).where(SystemSetting.key == key))
    if row is None:
        row = SystemSetting(key=key, value=payload.value, description=payload.description)
        db.add(row)
    else:
        if payload.value is not None:
            row.value = payload.value
        if payload.description is not None:
            row.description = payload.description
    record_audit(db, user_id=actor.id, action="SETTING_UPSERT", entity="system_settings", entity_id=key,
                 detail={"key": key},  # values are not logged: settings may hold sensitive data
                 ip_address=request.client.host if request.client else None)
    db.commit()
    _reg.invalidate()
    db.refresh(row)
    return row


def adv_snapshot(db: Session) -> dict:
    from app.services import settings_registry as _reg

    rows = {r.key: r for r in db.scalars(select(SystemSetting).where(
        SystemSetting.key.in_(list(_reg.REGISTRY)))).all()}
    items = []
    for d in _reg.REGISTRY.values():
        r = rows.get(d.key)
        stored = r.value if r else None
        eff = d.effective(stored)
        invalid = stored not in (None, "") and safe_invalid(d, stored)
        items.append({
            "key": d.key, "group": d.group, "label": d.label, "label_en": d.label_en,
            "type": d.type, "default": d.default, "min": d.min, "max": d.max, "unit": d.unit,
            "help": d.help, "consumer": d.consumer, "restart_required": d.restart_required,
            "stored": stored, "effective": eff, "is_default": r is None or stored in (None, ""),
            "stored_invalid": bool(invalid),
            "updated_at": r.updated_at.isoformat() if r is not None and r.updated_at else None,
        })
    return {"groups": [{"id": k, "label": v[0], "label_en": v[1]} for k, v in _reg.GROUPS.items()],
            "items": items}


def safe_invalid(d, stored) -> bool:
    from app.services import settings_registry as _reg
    try:
        d.parse(stored)
        return False
    except _reg.SettingError:
        return True


def adv_apply(db: Session, values: dict, actor: User, request: Request, action: str) -> dict:
    from app.services import settings_registry as _reg

    ok, errors, ignored = _reg.validate_many(values)
    if errors:
        raise HTTPException(status_code=422, detail={"message": "存在不合法的设置值，整批未保存", "errors": errors})
    existing = {r.key: r for r in db.scalars(select(SystemSetting).where(SystemSetting.key.in_(list(ok)))).all()}
    changes = {}
    now = datetime.now(timezone.utc)
    for k, v in ok.items():
        r = existing.get(k)
        old = r.value if r else None
        if old == v:
            continue
        if r is None:
            db.add(SystemSetting(key=k, value=v, description=_reg.REGISTRY[k].label))
        else:
            r.value = v
            r.updated_at = now
        changes[k] = {"old": old, "new": v}
    if changes:
        # 登记项都不含敏感内容，审计里记新旧值，方便追溯"谁把保留期改短了"
        record_audit(db, user_id=actor.id, action=action, entity="system_settings",
                     entity_id=",".join(sorted(changes))[:50], detail={"changes": changes},
                     ip_address=request.client.host if request.client else None)
    db.commit()
    return {"changed": sorted(changes), "unchanged": sorted(set(ok) - set(changes)),
            "ignored": sorted(ignored), **after_write(db)}


def after_write(db: Session) -> dict:
    from app.services import settings_registry as _reg
    _reg.invalidate()   # 运行时参数立即生效（本进程）
    return adv_snapshot(db)


def reset_advanced_settings(payload: dict, request: Request, db: Session = Depends(get_db),
                            actor: User = Depends(get_current_superuser)):
    """恢复默认值：删除对应行（消费方读不到行即用默认值）。keys 为空 = 全部登记项。"""
    from app.services import settings_registry as _reg

    keys = payload.get("keys") or list(_reg.REGISTRY)
    unknown = [k for k in keys if k not in _reg.REGISTRY]
    if unknown:
        raise HTTPException(status_code=422, detail=f"未登记的设置项：{unknown}")
    rows = db.scalars(select(SystemSetting).where(SystemSetting.key.in_(keys))).all()
    removed = {r.key: r.value for r in rows}
    for r in rows:
        db.delete(r)
    if removed:
        record_audit(db, user_id=actor.id, action="SETTINGS_ADVANCED_RESET", entity="system_settings",
                     entity_id=",".join(sorted(removed))[:50], detail={"removed": removed},
                     ip_address=request.client.host if request.client else None)
    db.commit()
    return {"reset": sorted(removed), **after_write(db)}


def export_advanced_settings(db: Session = Depends(get_db), _: User = Depends(get_current_superuser)):
    """导出全部登记项的生效值（含默认值），可在另一台 AIMS 上导入。"""
    from app.services import settings_registry as _reg
    import json as _json

    from app.deploy import APP_VERSION

    snap = adv_snapshot(db)
    body = {"format": "aims-settings", "version": 1, "app_version": APP_VERSION,
            "exported_at": datetime.now(timezone.utc).isoformat(),
            "values": {i["key"]: i["effective"] for i in snap["items"]}}
    return Response(content=_json.dumps(body, ensure_ascii=False, indent=2),
                    media_type="application/json",
                    headers={"Content-Disposition": 'attachment; filename="aims-settings.json"'})


def import_advanced_settings(payload: dict, request: Request, db: Session = Depends(get_db),
                             actor: User = Depends(get_current_superuser),
                             dry_run: bool = Query(False)):
    if payload.get("format") != "aims-settings" or not isinstance(payload.get("values"), dict):
        raise HTTPException(status_code=422, detail="不是 AIMS 设置导出文件（format 应为 aims-settings）")
    if dry_run:
        from app.services import settings_registry as _reg
        ok, errors, ignored = _reg.validate_many(payload["values"])
        cur = {i["key"]: i["stored"] for i in adv_snapshot(db)["items"]}
        return {"dry_run": True, "errors": errors, "ignored": ignored,
                "would_change": sorted(k for k, v in ok.items() if cur.get(k) != v)}
    return adv_apply(db, payload["values"], actor, request, "SETTINGS_ADVANCED_IMPORT")


def retention_preview(payload: dict | None = None, db: Session = Depends(get_db),
                      _: User = Depends(get_current_superuser)):
    """只统计不删除。payload 可带拟修改的保留天数 {key: days}，预览改短后的后果。"""
    from app.services import settings_registry as _reg
    from app.services.retention import preview_retention  # noqa: F401

    overrides = {}
    if payload:
        ok, errors, _ign = _reg.validate_many({k: v for k, v in payload.items() if k.endswith("_retention_days")})
        if errors:
            raise HTTPException(status_code=422, detail={"errors": errors})
        overrides = {k: int(v) for k, v in ok.items()}
    return {"items": preview_retention(db, overrides=overrides)}


def retention_run(request: Request, confirm: bool = Query(False), db: Session = Depends(get_db),
                  actor: User = Depends(get_current_superuser)):
    """立即按当前保留天数执行一次清理（与每日任务相同）。必须带 ?confirm=true。"""
    if not confirm:
        raise HTTPException(status_code=400, detail="立即清理会永久删除数据：请带 ?confirm=true 重新请求")
    from app.services.retention import run_retention

    result = run_retention(db)
    record_audit(db, user_id=actor.id, action="RETENTION_RUN_MANUAL", entity="system_settings",
                 detail={"deleted": result}, ip_address=request.client.host if request.client else None)
    db.commit()
    return {"deleted": result, "total": sum(result.values())}


def run_security_check(request: Request, db: Session = Depends(get_db),
                       actor: User = Depends(get_current_superuser)):
    """在服务内部检查当前安全状态（只读）。仅超管；每次检测记审计（只记分数与失败项名称）。"""
    from app.services import security_check

    result = security_check.run(db)
    record_audit(db, user_id=actor.id, action="SECURITY_CHECK", entity="system",
                 detail={"score": result["score"], "fail": [i["name"] for i in result["items"] if i["status"] == "fail"]},
                 ip_address=request.client.host if request.client else None)
    db.commit()
    return result
