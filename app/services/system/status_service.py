"""系统状态采集（阶段 F：自 app/api/v1/system.py 下沉）。

统一后台组件清单（/system/components）与运行指标快照（/system/metrics）。
目录占用与 llama 引擎探测带进程级缓存（缓存对象与路由模块共享同一 dict，
测试可通过 app.api.v1.system._DIR_SIZE_CACHE 预置/清空）。
"""
from __future__ import annotations

from fastapi import Depends, Query, Response
from sqlalchemy.orm import Session

from app.api.deps import get_current_superuser, get_current_user, get_db
from app.models.system import User

_DIR_SIZE_TTL_SECONDS = 300.0
_DIR_SIZE_CACHE: dict[str, tuple[float, float | None]] = {}
_LLAMA_ENGINE_INFO: tuple | None = None


def list_components(db: Session = Depends(get_db), _: User = Depends(get_current_user)):
    import platform as _platform
    import sys as _sys
    import time as _time
    from pathlib import Path

    from app.deploy import APP_VERSION
    from app.core.config import settings
    from sqlalchemy import text as _text

    def _dir_size_mb(p) -> float | None:
        key = str(p)
        now = _time.monotonic()
        hit = _DIR_SIZE_CACHE.get(key)
        if hit is not None and now - hit[0] < _DIR_SIZE_TTL_SECONDS:
            return hit[1]
        try:
            base = Path(p)
            if not base.exists():
                value = None
            else:
                total = sum(f.stat().st_size for f in base.rglob("*") if f.is_file())
                value = round(total / (1024 * 1024), 1)
        except Exception:
            value = None
        _DIR_SIZE_CACHE[key] = (now, value)
        return value

    components: list[dict] = []

    components.append({
        "name": "Backend (FastAPI)",
        "category": "service",
        "version": APP_VERSION,
        "arch": _platform.machine(),
        "path": str(Path(__file__).resolve().parents[2]),
        "status": "running",
        "license": "proprietary",
        "python": _sys.version.split()[0],
    })

    db_size = None
    pg_version = None
    vector_enabled = False
    try:
        pg_version = db.execute(_text("SELECT version()")).scalar()
        if pg_version:
            pg_version = pg_version.split("on ")[0].strip()
        db_size = db.execute(_text("SELECT pg_size_pretty(pg_database_size(current_database()))")).scalar()
        vector_enabled = db.execute(
            _text("SELECT EXISTS(SELECT 1 FROM pg_extension WHERE extname='vector')")
        ).scalar() is True
    except Exception:
        pg_version = None  # SQLite 等非 PG 后端
    components.append({
        "name": "PostgreSQL",
        "category": "database",
        "version": pg_version,
        "arch": None,
        "path": None,
        "status": "running" if pg_version else "not-applicable",
        "license": "PostgreSQL Licence",
        "database_size": db_size,
    })
    components.append({
        "name": "pgvector",
        "category": "extension",
        "version": None,
        "arch": None,
        "path": None,
        "status": "enabled" if vector_enabled else "not-installed",
        "license": "PostgreSQL Licence",
    })

    # AI 引擎（llama.cpp；未安装时如实报告）。import llama_cpp 在打包 EXE 里要
    # 加载整个推理 DLL（秒级），每次点开页签都来一遍不可接受——结果进程级缓存。
    global _LLAMA_ENGINE_INFO  # noqa: F824
    if _LLAMA_ENGINE_INFO is None:
        try:
            import llama_cpp as _llama
            _LLAMA_ENGINE_INFO = (getattr(_llama, "__version__", None),
                                  str(Path(_llama.__file__).parent), "installed")
        except Exception:
            _LLAMA_ENGINE_INFO = (None, None, "not-installed")
    engine_version, engine_path, engine_status = _LLAMA_ENGINE_INFO
    components.append({
        "name": "AI Engine (llama.cpp)",
        "category": "service",
        "version": engine_version,
        "arch": None,
        "path": engine_path,
        "status": engine_status,
        "license": "MIT",
    })

    # 前端与文档解析组件
    frontend = Path(__file__).resolve().parents[2] / "frontend.html"
    components.append({
        "name": "Frontend (单文件应用)",
        "category": "resource",
        "version": None,
        "arch": None,
        "path": str(frontend) if frontend.exists() else None,
        "status": "installed" if frontend.exists() else "missing",
        "license": "proprietary",
    })

    # 目录占用汇总（模型/日志/备份）。注意：Settings 里没有 AIMS_DATA_ROOT 字段，
    # 原来的 getattr(settings, ...) 恒为 None——这个功能静默失效了很久。数据根
    # 以部署布局为准（AIMS_DATA_ROOT 环境变量 / 安装布局），源码运行时是仓库就地目录。
    try:
        from app.deploy.paths import load_layout as _load_layout

        root = _load_layout().base
        usage = {
            "models_mb": _dir_size_mb(root / "Models"),
            "logs_mb": _dir_size_mb(root / "Logs"),
            "backup_mb": _dir_size_mb(root / "Backup"),
            "database_mb": _dir_size_mb(root / "Database"),
        }
    except Exception:
        usage = {}

    return {"app_version": APP_VERSION, "python_version": _sys.version.split()[0],
            "platform": f"{_platform.system()} {_platform.release()}",
            "components": components, "disk_usage": usage}


def runtime_metrics(
    db: Session = Depends(get_db),
    _: User = Depends(get_current_superuser),
    format: str = Query("json", pattern="^(json|prometheus)$",
                        description="json: 结构化快照；prometheus: 文本抓取格式"),
):
    """当前进程的运行指标快照 / Prometheus 抓取端点。

    仅超管可读：内容含进程 ID、内存、线程数、路由分布，属运维数据，普通业务用户
    不需要也不应该看到（同一套 RBAC 原则，见 /system/users）。

    指标来自进程内计数器（`app/core/metrics.py`），重启即清零——单机部署下这是
    可接受的，也让"重启后指标异常"本身成为一条有用的信号。数据库连接池状态在
    PostgreSQL + QueuePool 下如实返回，SQLite/NullPool 返回 null。
    """
    from fastapi.responses import PlainTextResponse

    from app.core.metrics import REGISTRY

    if format == "prometheus":
        return PlainTextResponse(REGISTRY.prometheus(),
                                 headers={"Cache-Control": "no-store"})

    snap = REGISTRY.snapshot()
    pool_status = None
    try:
        pool = db.get_bind().pool
        pool_status = {"class": type(pool).__name__}
        if hasattr(pool, "status"):
            pool_status["status"] = pool.status()
        if hasattr(pool, "size") and callable(pool.size):
            pool_status.update({"size": pool.size(), "checkedout": pool.checkedout(),
                                "overflow": pool.overflow()})
    except Exception:
        pool_status = None
    snap["database"] = {"dialect": db.get_bind().dialect.name, "pool": pool_status}
    return snap
