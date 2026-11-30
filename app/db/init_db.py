"""Database initialization: create all tables + optional demo seed data.

Works for both PostgreSQL (Docker) and SQLite (standalone EXE).
"""
from __future__ import annotations
import re

import logging
from datetime import datetime, timedelta, timezone
from random import random

from sqlalchemy import select, text
from sqlalchemy.orm import Session

from app.core.config import settings
from app.db.base import Base
from app.db.session import get_engine, get_session_factory

# Import all models so Base.metadata is complete
import app.models  # noqa: F401

logger = logging.getLogger("aims.init_db")


def _ensure_sqlite_knowledge_fts(engine) -> None:
    """Create the FTS5 virtual table + sync triggers used for offline keyword
    search over knowledge_chunks on SQLite (no pgvector / pg_trgm available),
    and backfill any rows that existed before this table was introduced.

    Safe to call repeatedly; swallows errors so a build of SQLite without the
    FTS5 module compiled in can't take down startup (rag.py falls back to a
    full bag-of-words scan in that case).
    """
    try:
        with engine.begin() as conn:
            # tokenize='trigram': the default unicode61 tokenizer never splits
            # CJK text into words (a whole run of Chinese characters is one
            # token), so it can't do useful keyword search on Chinese content.
            # trigram indexes overlapping 3-character windows instead, which
            # supports substring search for Chinese and still works for
            # English/numbers (see _fts_match_expr in app/services/rag.py).
            conn.execute(text(
                "CREATE VIRTUAL TABLE IF NOT EXISTS knowledge_chunks_fts USING fts5("
                "content, content='knowledge_chunks', content_rowid='id', tokenize='trigram')"
            ))
            conn.execute(text(
                "CREATE TRIGGER IF NOT EXISTS knowledge_chunks_ai AFTER INSERT ON knowledge_chunks BEGIN "
                "INSERT INTO knowledge_chunks_fts(rowid, content) VALUES (new.id, new.content); END"
            ))
            conn.execute(text(
                "CREATE TRIGGER IF NOT EXISTS knowledge_chunks_ad AFTER DELETE ON knowledge_chunks BEGIN "
                "INSERT INTO knowledge_chunks_fts(knowledge_chunks_fts, rowid, content) VALUES ('delete', old.id, old.content); END"
            ))
            conn.execute(text(
                "CREATE TRIGGER IF NOT EXISTS knowledge_chunks_au AFTER UPDATE ON knowledge_chunks BEGIN "
                "INSERT INTO knowledge_chunks_fts(knowledge_chunks_fts, rowid, content) VALUES ('delete', old.id, old.content); "
                "INSERT INTO knowledge_chunks_fts(rowid, content) VALUES (new.id, new.content); END"
            ))
            # Backfill rows inserted before the FTS table existed.
            conn.execute(text(
                "INSERT INTO knowledge_chunks_fts(rowid, content) "
                "SELECT id, content FROM knowledge_chunks "
                "WHERE id NOT IN (SELECT rowid FROM knowledge_chunks_fts)"
            ))
        logger.info("Knowledge base FTS5 index ready (SQLite).")
    except Exception:
        logger.warning("Could not set up FTS5 for knowledge_chunks — falling back to bag-of-words search.", exc_info=True)


def _ensure_postgres_extras(engine) -> None:
    """Postgres-only objects that plain `Base.metadata.create_all()` cannot express.

    TimescaleDB hypertable + pgvector ivfflat index live in app/deploy/schema.py,
    which (a) checks whether each extension is actually installed, (b) falls back
    to a BRIN index on `measurements.time` when TimescaleDB is absent, and (c) is
    also what the installer/launcher run before the app starts. Doing the same work
    here again with blind SQL produced a scary traceback in every log on every
    start of a Windows install (no TimescaleDB build exists for Windows) while the
    app was in fact completely healthy — so this now delegates instead of guessing.
    """
    try:
        from app.deploy.schema import ensure_postgres_extras

        report = ensure_postgres_extras(engine)
        if report.get("notes"):
            logger.info("Postgres extras: %s", "; ".join(report["notes"]))
        else:
            logger.info("Postgres extras ready (hypertable=%s vector_index=%s brin=%s)",
                        report.get("hypertable"), report.get("vector_index"), report.get("brin_index"))
    except Exception:
        logger.warning("Could not apply Postgres extras (continuing with plain tables).", exc_info=True)


def _ensure_sqlite_measurement_import_columns(engine) -> None:
    """SQLite has no Alembic in the standalone EXE: create_all() never adds columns to a
    table that already exists, so add measurement_imports.source / external_database_id
    (云数据 <-> 数据管理 绑定) to databases created before those columns existed."""
    try:
        with engine.begin() as conn:
            have = {r[1] for r in conn.execute(text("PRAGMA table_info(measurement_imports)")).fetchall()}
            if have and "source" not in have:
                conn.execute(text("ALTER TABLE measurement_imports ADD COLUMN source VARCHAR(20) NOT NULL DEFAULT 'local'"))
            if have and "external_database_id" not in have:
                conn.execute(text("ALTER TABLE measurement_imports ADD COLUMN external_database_id INTEGER"))
    except Exception:
        logger.warning("Could not add source columns to measurement_imports.", exc_info=True)


# 闭环(报警->AI诊断->工单->维修结果->AI反馈)新增的列。SQLite(独立 EXE)没有 Alembic,
# create_all() 不会给已存在的表加列, 所以对旧库在这里补。新表(ai_diagnosis_feedback)由 create_all 建。
_SQLITE_CHAIN_COLUMNS: dict[str, dict[str, str]] = {
    "users": {"must_change_password": "BOOLEAN NOT NULL DEFAULT 0"},
    "alarms": {"alarm_type": "VARCHAR(20) NOT NULL DEFAULT 'process'"},
    "ai_diagnoses": {
        "alarm_id": "INTEGER REFERENCES alarms(id) ON DELETE SET NULL",
        "source": "VARCHAR(20) DEFAULT 'manual'",
        "evidence": "JSON",
        # 阶段 C（016）：人工确认闭环字段，空 = 待审核
        "confirm_status": "VARCHAR(20)",
        "confirmed_by": "VARCHAR(100)",
        "confirmed_cause": "TEXT",
        "repair_verification_result": "TEXT",
    },
    "work_orders": {
        "description": "TEXT",
        "diagnosis_id": "INTEGER REFERENCES ai_diagnoses(id) ON DELETE SET NULL",
        "sop_id": "INTEGER REFERENCES maintenance_sop(id) ON DELETE SET NULL",
    },
    "maintenance_records": {"outcome": "VARCHAR(20)", "root_cause": "TEXT"},
    # 真实本地模型(GGUF)支持新增的列。旧 SQLite 库缺这三列时, 任何 db.query(AICorePack)
    # 都会报 "no such column: ai_core_packs.storage", 表现为模型列表/切换/聊天全部不可用。
    "ai_core_packs": {
        "storage": "VARCHAR(10) DEFAULT 'db'",
        "file_path": "VARCHAR(500)",
        "sha256": "VARCHAR(64)",
    },
    # 安全报告 H-03：每网关采集密钥的 SHA-256（明文只在创建/轮换时返回一次）。
    "gateways": {
        "ingest_secret_hash": "VARCHAR(128)",
    },
    # RAG 2.0（阶段 B）：knowledge_chunks 结构化工业元数据列。DDL 必须匹配
    # _DDL_RE（无点号），所以 authority_weight 用 DEFAULT 1（REAL 亲和性读回 1.0）、
    # document_version 不带默认值（ORM 侧 default 兜底）。
    "knowledge_chunks": {
        "device_family": "VARCHAR(64)",
        "device_model": "VARCHAR(64)",
        "component": "VARCHAR(64)",
        "alarm_code": "VARCHAR(64)",
        "fault_type": "VARCHAR(64)",
        "symptom": "TEXT",
        "cause": "TEXT",
        "solution": "TEXT",
        "document_source": "VARCHAR(128)",
        "document_version": "VARCHAR(32)",
        "applicable_condition": "VARCHAR(256)",
        "authority_weight": "FLOAT NOT NULL DEFAULT 1",
        "is_active": "INTEGER NOT NULL DEFAULT 1",
    },
}


_IDENT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,62}$")
_DDL_RE = re.compile(r"^[A-Za-z0-9_ (),']{1,120}$")


def _safe_ident(name: str) -> str:
    if not _IDENT_RE.fullmatch(name):
        raise ValueError(f"Illegal SQL identifier: {name!r}")
    return name


def _safe_ddl(ddl: str) -> str:
    if not _DDL_RE.fullmatch(ddl):
        raise ValueError(f"Illegal SQL column DDL: {ddl!r}")
    return ddl


def _ensure_sqlite_chain_columns(engine) -> None:
    for table, cols in _SQLITE_CHAIN_COLUMNS.items():
        try:
            safe_table = _safe_ident(table)
            with engine.begin() as conn:
                have = {r[1] for r in conn.execute(text(f"PRAGMA table_info({safe_table})")).fetchall()}
                if not have:
                    continue
                for name, ddl in cols.items():
                    if name not in have:
                        safe_col = _safe_ident(name)
                        safe_ddl = _safe_ddl(ddl)
                        conn.execute(text(f"ALTER TABLE {safe_table} ADD COLUMN {safe_col} {safe_ddl}"))
                        if table == "users" and name == "must_change_password":
                            # 旧库升级：补列的同时把开发管理员先行置位，覆盖“持有旧刷新
                            # 令牌、升级后一直没用口令登录过”的窗口（登录栓住见
                            # security.uses_default_password）。该账号本来就必须
                            # 改密（默认口令或随机一次性口令），置位后首次登录即被要求改密；
                            # 极少数用 BOOTSTRAP 自定义口令的老库开发管理员会被要求多改一次密码。
                            dev_admin = (settings.DEV_ADMIN_USERNAME or "").strip() or "admin"
                            conn.execute(
                                text("UPDATE users SET must_change_password = 1 WHERE username = :u"),
                                {"u": dev_admin},
                            )
        except Exception:
            logger.warning("Could not add chain columns to %s.", table, exc_info=True)


def _backfill_chunk_device_model(engine) -> None:
    """RAG 2.0 回填：把文档挂的设备型号名回填到 chunk.device_model（幂等，
    只填 NULL）。与 Alembic 015 迁移内的回填 SQL 一致；SQLite 独立 EXE
    没有 Alembic，所以这里也要做一份。失败只告警，不阻断启动。"""
    try:
        with engine.begin() as conn:
            conn.execute(text(
                """
                UPDATE knowledge_chunks
                SET device_model = (
                    SELECT dm.model_name
                    FROM knowledge_documents kd
                    JOIN device_models dm ON dm.id = kd.device_model_id
                    WHERE kd.id = knowledge_chunks.document_id
                )
                WHERE device_model IS NULL
                  AND EXISTS (
                    SELECT 1 FROM knowledge_documents kd2
                    WHERE kd2.id = knowledge_chunks.document_id
                      AND kd2.device_model_id IS NOT NULL
                  )
                """
            ))
    except Exception:
        logger.warning("Could not backfill knowledge_chunks.device_model.", exc_info=True)


def create_tables() -> None:
    """Create all tables defined in ORM models (idempotent)."""
    logger.info("Creating database tables (if not exist)...")
    engine = get_engine()
    Base.metadata.create_all(bind=engine)
    if settings.is_sqlite:
        _ensure_sqlite_measurement_import_columns(engine)
        _ensure_sqlite_chain_columns(engine)
        _ensure_sqlite_knowledge_fts(engine)
    else:
        _ensure_postgres_extras(engine)
    _backfill_chunk_device_model(engine)
    logger.info("Tables ready.")


def _seed_roles(db: Session) -> None:
    """Idempotently create the built-in roles (no users, no credentials)."""
    from app.models.system import Role

    for code, name, desc in (
        ("admin", "Administrator", "Full system access"),
        ("engineer", "Engineer", "Device & maintenance operations"),
        ("viewer", "Viewer", "Read-only access"),
        # P0（1.0.13）：操作级权限分权。operator 只读 + 确认报警；maintainer
        # 可写标定 + 确认/解决报警。auditor 不内置：它是自定义角色的惯用名
        # （旧测试用它当例子），管理员需要时自行建角色再授 audit.export。
        ("operator", "Operator", "Read-only, acknowledge alarms"),
        ("maintainer", "Maintainer", "Calibration and maintenance operations"),
    ):
        if db.scalar(select(Role).where(Role.code == code)) is None:
            db.add(Role(code=code, name=name, description=desc))
    db.flush()


# Alias: secure 包的 manage_users.py 从 app.db.init_db 导入 _ensure_roles;
# 它与 _seed_roles 是同一份角色种子(secure 版末尾多一次 commit, 这里用 flush
# 即可, 调用方随后会 commit)。只为兼容该引用, 其余代码请用 _seed_roles。
_ensure_roles = _seed_roles


# 最近一次 init_db() 是否创建了首个管理员（bootstrap/dev）。provision 用它决定
# 是否把「首次登录凭据」写给用户——只有真的新建了账号才值得写，避免把改过
# 密码的旧凭据再次落盘误导用户。
BOOTSTRAP_ADMIN_CREATED = False


def _write_dev_first_login(username: str, password: str) -> None:
    """Write the one-time first-admin password to first-login.txt next to the
    SQLite database file (security report H-01: the random password has to
    reach the operator somehow, and the installer flow already uses exactly
    this file in Config/). Skipped for :memory: databases (tests) and for
    PostgreSQL (provision writes the file from secrets instead). Never raises:
    a failed write must not break startup — the password is still logged as
    "see first-login.txt", and the operator can reset it via CLI."""
    try:
        from app.deploy.conf import write_first_login_credentials
        from app.deploy.paths import Layout

        db_path = settings.sqlite_path
        if db_path is None or str(db_path) in (":memory:", ".") or db_path.suffix not in (".db", ".sqlite", ".sqlite3"):
            return
        config_dir = db_path.resolve().parent / "Config"
        config_dir.mkdir(parents=True, exist_ok=True)
        write_first_login_credentials(
            Layout(root=db_path.resolve().parent, data_root=db_path.resolve().parent),
            username=username, password=password)
        logger.warning("First-login credentials written to %s", config_dir / "first-login.txt")
    except Exception:
        logger.warning("Could not write first-login.txt; reset the admin password with "
                       "`python -m app.cli reset-password --username %s`.", username, exc_info=True)


def _bootstrap_admin(db: Session) -> str | None:
    """Create the FIRST administrator, only if the users table is empty AND the
    credentials were injected from outside (BOOTSTRAP_ADMIN_USERNAME / _PASSWORD).

    Returns the generated one-time password when a fresh-install admin was
    created with a random password (security report H-01), else None.

    Without injected credentials, outside production, a first administrator is
    created with a one-time RANDOM password (security report H-01: there is no
    well-known default password any more; the random password is written to
    first-login.txt next to the database) so a fresh instance can be logged
    into. In production there is no built-in account: the operator must inject
    BOOTSTRAP_ADMIN_* or run `python -m app.cli create-admin`."""
    from app.core.security import hash_password, validate_password_strength
    from app.models.system import Role, User, UserRole

    if db.execute(select(User).limit(1)).scalar_one_or_none() is not None:
        return None
    username = settings.BOOTSTRAP_ADMIN_USERNAME.strip()
    password = settings.BOOTSTRAP_ADMIN_PASSWORD
    dev_admin = False
    if not username or not password:
        if settings.dev_admin_allowed:
            # Security report H-01: fresh installs get a RANDOM one-time
            # password (written to first-login.txt, see below) — never the old
            # public admin/admin123. The password policy is intentionally
            # skipped: the value is generated, not chosen by a human.
            from app.deploy.conf import new_bootstrap_password

            username = settings.DEV_ADMIN_USERNAME.strip() or "admin"
            password = new_bootstrap_password()
            dev_admin = True
        else:
            logger.warning(
                "No users exist and no BOOTSTRAP_ADMIN_USERNAME/BOOTSTRAP_ADMIN_PASSWORD were provided. "
                "Create the first administrator with:  python -m app.cli create-admin"
            )
            return None
    if not dev_admin:
        try:
            validate_password_strength(password, username)
        except ValueError as e:
            raise RuntimeError(f"BOOTSTRAP_ADMIN_PASSWORD rejected: {e}") from e

    admin = User(username=username, hashed_password=hash_password(password),
                 full_name="System Administrator", is_superuser=True,
                 must_change_password=dev_admin)
    db.add(admin)
    db.flush()
    role = db.scalar(select(Role).where(Role.code == "admin"))
    if role is not None:
        db.add(UserRole(user_id=admin.id, role_id=role.id))
    db.commit()
    global BOOTSTRAP_ADMIN_CREATED
    BOOTSTRAP_ADMIN_CREATED = True
    if dev_admin:
        logger.warning("First administrator %r created with a one-time random password "
                       "(see first-login.txt next to the database). Change it on first "
                       "login; production refuses this account.", username)
        _write_dev_first_login(username, password)
        return password
    else:
        logger.info("Bootstrap administrator %r created from injected credentials. "
                    "Remove BOOTSTRAP_ADMIN_PASSWORD from the environment now.", username)
    return None


def _seed_demo_data_if_empty(db: Session) -> None:
    """Optional demo devices/alarms/etc. Never runs in production and never creates
    user accounts. Enabled only with SEED_DEMO_DATA=true."""
    from app.models.system import User
    from app.models.device import DeviceModel, Device, DeviceComponent, Gateway, GatewayDevice
    from app.models.measurement import Measurement
    from app.models.alarm import AlarmRule, Alarm
    from app.models.maintenance import MaintenanceSOP
    from app.models.analysis import DashboardSnapshot

    if db.execute(select(Device).limit(1)).scalar_one_or_none() is not None:
        logger.info("Devices already exist — skip demo seeding.")
        return

    logger.info("Seeding demo data...")
    # demo rows that record an author use the first superuser, if one exists (else NULL)
    owner_id = db.scalar(select(User.id).where(User.is_superuser.is_(True)).order_by(User.id).limit(1))

    # Device models
    models = [
        DeviceModel(model_name="GC-2000", manufacturer="AnalyzerCo", analyzer_type="GC",
                    description="Process gas chromatograph"),
        DeviceModel(model_name="FTIR-500", manufacturer="AnalyzerCo", analyzer_type="FTIR",
                    description="Fourier-transform infrared analyzer"),
    ]
    db.add_all(models)
    db.flush()

    # Devices
    devices = [
        Device(
            device_code="Analyzer-001",
            name="Process Gas Analyzer 001",
            model_id=models[0].id,
            protocol="Modbus TCP",
            location="Unit 1 - Rack A",
            status="online",
            health_score=96.5,
            ip_address="10.0.1.11",
            installed_at=datetime(2023, 5, 10).date(),
        ),
        Device(
            device_code="Analyzer-002",
            name="Process Gas Analyzer 002",
            model_id=models[1].id,
            protocol="OPC UA",
            location="Unit 2 - Rack B",
            status="warning",
            health_score=82.0,
            ip_address="10.0.1.12",
            installed_at=datetime(2023, 8, 22).date(),
        ),
    ]
    db.add_all(devices)
    db.flush()

    # Components
    component_names = [
        "Nitrogen", "Carbon Monoxide", "Carbon Dioxide", "Methane", "Ethylene",
        "Propylene", "All Butenes", "All Pentenes", "1,3-Butadiene", "Hydrogen Sulfide",
        "Ethane", "Propane", "Isobutane", "n-Butane", "Isopentane",
        "n-Pentane", "Hexane+", "Hydrogen",
    ]
    for d in devices:
        for name in component_names:
            db.add(DeviceComponent(
                device_id=d.id,
                component_name=name,
                unit="%",
                is_major=True,
                low_limit=0,
                high_limit=100,
            ))

    # Gateway
    gw = Gateway(
        gateway_code="GW-001",
        name="Field Gateway 001",
        ip_address="10.0.1.1",
        protocol="MQTT",
        status="online",
        last_heartbeat=datetime.now(timezone.utc),
    )
    db.add(gw)
    db.flush()
    for d in devices:
        db.add(GatewayDevice(gateway_id=gw.id, device_id=d.id))

    # Sample measurements (last 24h, hourly) for Analyzer-001
    now = datetime.now(timezone.utc)
    d0 = devices[0]
    for n in range(24):
        t = now - timedelta(hours=n)
        db.add(Measurement(
            time=t,
            device_id=d0.id,
            component_name="Nitrogen",
            value=40 + random() * 5,
            quality="good",
        ))
        db.add(Measurement(
            time=t,
            device_id=d0.id,
            component_name="Methane",
            value=25 + random() * 3,
            quality="good",
        ))

    # Alarm rule + one active alarm on Analyzer-002
    d1 = devices[1]
    rule = AlarmRule(
        device_id=d1.id,
        component_name="Methane",
        rule_type="threshold",
        low_limit=20,
        high_limit=30,
        severity="warning",
    )
    db.add(rule)
    db.flush()
    db.add(Alarm(
        device_id=d1.id,
        rule_id=rule.id,
        component_name="Methane",
        severity="warning",
        message="Methane concentration approaching high limit",
        value=29.4,
        status="active",
    ))

    # Maintenance SOPs
    db.add(MaintenanceSOP(
        device_model_id=models[0].id,
        sop_type="Calibration",
        title="GC-2000 Calibration Procedure",
        content="Step 1: Isolate sample line...\nStep 2: Inject calibration gas...\nStep 3: Verify component sum 99-104%...",
        version="1.0",
    ))
    db.add(MaintenanceSOP(
        device_model_id=models[1].id,
        sop_type="Maintenance",
        title="FTIR-500 Routine Maintenance",
        content="Step 1: Check purge gas pressure...\nStep 2: Clean optical windows...",
        version="1.0",
    ))


    # Spare parts
    from app.models.maintenance import SparePart, WorkOrder, Asset
    db.add_all([
        SparePart(part_code="SP-GC-COL", name="GC Column GC-2000", device_model_id=models[0].id,
                  stock_qty=5, unit_price=1200.0, supplier="AnalyzerCo"),
        SparePart(part_code="SP-FTIR-CELL", name="FTIR Sample Cell", device_model_id=models[1].id,
                  stock_qty=3, unit_price=850.0, supplier="AnalyzerCo"),
        SparePart(part_code="SP-FILTER", name="Sample Filter Element", device_model_id=None,
                  stock_qty=20, unit_price=45.0, supplier="Generic"),
    ])

    # Assets linked to devices
    db.add_all([
        Asset(asset_code="AST-001", device_id=devices[0].id, name="Process Gas Analyzer 001",
              category="Analyzer", purchase_date=datetime(2023, 5, 10).date(),
              purchase_value=280000, depreciation_years=10, current_value=196000, status="in_use"),
        Asset(asset_code="AST-002", device_id=devices[1].id, name="Process Gas Analyzer 002",
              category="Analyzer", purchase_date=datetime(2023, 8, 22).date(),
              purchase_value=320000, depreciation_years=10, current_value=256000, status="in_use"),
    ])

    # One open work order
    db.add(WorkOrder(
        device_id=devices[1].id, title="Investigate Methane high reading",
        order_type="repair", priority="high", status="open", created_by=owner_id,
    ))

    # Knowledge base demo
    from app.models.knowledge import KnowledgeDocument, KnowledgeChunk
    kdoc = KnowledgeDocument(
        title="GC-2000 Troubleshooting Guide",
        doc_type="manual",
        device_model_id=models[0].id,
        uploaded_by=owner_id,
        status="ready",
    )
    db.add(kdoc)
    db.flush()
    db.add_all([
        KnowledgeChunk(document_id=kdoc.id, chunk_index=0,
            content="If Methane reading is high, check sample line leak and calibration gas purity.",
            device_family="GC", component="sample line", fault_type="high reading",
            symptom="Methane reading is high",
            solution="Check sample line leak and calibration gas purity.",
            document_source="GC-2000 Troubleshooting Guide", document_version="1.0"),
        KnowledgeChunk(document_id=kdoc.id, chunk_index=1,
            content="GC-2000 column replacement procedure: cool down, isolate carrier gas, replace column, leak check.",
            device_family="GC", component="column", fault_type="maintenance",
            solution="Cool down, isolate carrier gas, replace column, leak check.",
            document_source="GC-2000 Troubleshooting Guide", document_version="1.0"),
        KnowledgeChunk(document_id=kdoc.id, chunk_index=2,
            content="Common alarm: Flame Ionization Detector flame out — verify hydrogen and air supply pressures.",
            device_family="GC", component="FID", alarm_code="FID_FLAME_OUT",
            fault_type="detector alarm", symptom="Flame Ionization Detector flame out",
            solution="Verify hydrogen and air supply pressures.",
            document_source="GC-2000 Troubleshooting Guide", document_version="1.0"),
    ])

    # Lab samples for correlation demo
    from app.models.maintenance import LabSample
    for i, (lab_v, online_v) in enumerate([(25.1, 25.4), (26.0, 26.3), (24.5, 24.8), (27.2, 27.0)]):
        db.add(LabSample(
            device_id=devices[0].id, component_name="Methane",
            sample_no=f"LAB-2024-{i+1:03d}", lab_value=lab_v, online_value=online_v,
            created_by=owner_id,
        ))

    # System settings
    from app.models.system import SystemSetting
    db.add_all([
        SystemSetting(key="site_name", value="AIMS Demo Plant", description="Display name"),
        SystemSetting(key="data_retention_days", value="365", description="Measurement retention"),
        # P0（1.0.13）：审计保留期可配，默认 730 天（retention.py 的回退值与之一致）；
        # 管理员可在系统设置里 PUT /system/settings/audit_log_retention_days 改。
        SystemSetting(key="audit_log_retention_days", value="730", description="Audit log retention"),
        SystemSetting(key="alarm_email_enabled", value="false", description="Send alarm emails"),
    ])


    # Dashboard snapshot
    db.add(DashboardSnapshot(
        total_devices=2,
        online_devices=1,
        alarms_today=1,
        faults=0,
        open_work_orders=1,
    ))

    _seed_permissions(db)
    db.commit()
    logger.info("Demo data seeded (no accounts were created).")


def _ensure_indexes(engine) -> None:
    """Indexes added after the first release; CREATE INDEX IF NOT EXISTS is portable
    (SQLite + PostgreSQL) and create_all() never adds indexes to existing tables."""
    stmts = (
        "CREATE INDEX IF NOT EXISTS idx_audit_created ON audit_logs (created_at)",
        "CREATE INDEX IF NOT EXISTS idx_audit_user_action ON audit_logs (user_id, action)",
    )
    try:
        with engine.begin() as conn:
            for stmt in stmts:
                conn.execute(text(stmt))
    except Exception:
        logger.warning("Could not create audit_logs indexes.", exc_info=True)


_LEGACY_NON_ADMIN_DEMO_USERS = ("system", "operator", "maintainer")


def _disable_legacy_demo_accounts(db: Session) -> int:
    """Databases created by older builds still contain the seeded demo accounts.
    Any account that still requires its initial password change, or still
    authenticates with a well-known common password, is deactivated, its
    sessions are revoked and the event is audited. The operator must set a
    real password (`python -m app.cli reset-password`) and re-enable it.

    判定不写任何默认口令明文：开发管理员靠 user.must_change_password 列
    （登录时栓住，旧库升级补列时先行置位）；其余遗留演示账号靠存储哈希与
    弱口令表比对（见 app.core.security.is_common_password_hash，五个旧演示
    口令都在该表里）。明确放行的开发管理员（非生产环境）不受影响。
    """
    from datetime import datetime, timezone

    from app.core.security import is_common_password_hash
    from app.models.system import User
    from app.services.audit import record_audit
    from app.services.auth_sessions import revoke_all_for_user

    disabled = 0
    dev_admin_name = settings.DEV_ADMIN_USERNAME.strip() or "admin"
    candidates = db.scalars(
        select(User).where(
            User.is_active.is_(True),
            User.username.in_((dev_admin_name, "admin", *_LEGACY_NON_ADMIN_DEMO_USERS)),
        )
    ).all()

    for user in candidates:
        if settings.dev_admin_allowed and user.username in (dev_admin_name, "admin"):
            continue
        if user.must_change_password or is_common_password_hash(user.hashed_password):
            user.is_active = False
            revoke_all_for_user(db, user.id, datetime.now(timezone.utc))
            record_audit(
                db, user_id=None, action="SECURITY_DEFAULT_ACCOUNT_DISABLED",
                entity="users", entity_id=user.id, detail={"username": user.username},
            )
            logger.error(
                "Account %r still requires initial password change or uses a default password: "
                "it has been DISABLED. Run `python -m app.cli reset-password --username %s` to recover it.",
                user.username, user.username,
            )
            disabled += 1
    if disabled:
        db.commit()
    return disabled


def init_db(seed: bool = True) -> None:
    """Full initialization: create tables, built-in roles/permissions and — only when
    credentials were injected — the first administrator.

    `seed=True` additionally loads demo devices *iff* SEED_DEMO_DATA=true and the
    environment is not production. No account is ever created implicitly."""
    create_tables()
    _ensure_indexes(get_engine())
    db = get_session_factory()()
    try:
        _seed_roles(db)
        _seed_permissions(db)
        db.commit()
        _disable_legacy_demo_accounts(db)
        _bootstrap_admin(db)
        if seed and settings.SEED_DEMO_DATA and not settings.is_production:
            _seed_demo_data_if_empty(db)
    except RuntimeError:
        raise  # e.g. weak bootstrap password: must abort startup
    except Exception:
        logger.exception("Database seeding failed")
        db.rollback()
    finally:
        db.close()


def _seed_permissions(db: Session) -> None:
    """Idempotently seed fine-grained permissions used by the industrial APIs."""
    from app.models.system import Permission, Role, RolePermission
    items = [
        ("device.read","Device read","device"),("device.write","Device write","device"),
        ("tag.read","TAG read","tag"),("tag.write","TAG write","tag"),
        ("communication.read","Communication read","communication"),("communication.write","Communication write","communication"),
        ("measurement.read","Measurement read","measurement"),("measurement.write","Measurement write","measurement"),("measurement.import","Measurement import","measurement"),
        ("alarm.ack","Acknowledge alarm","alarm"),("alarm.close","Close alarm","alarm"),
        ("alarm.rule.write","Manage alarm rules","alarm"),
        ("alarm.write","Create alarm","alarm"),
        ("asset.write","Write asset","asset"),
        ("lab.write","Write lab sample","lab"),
        ("template.write","Write template","template"),
        ("analysis.write","Write analysis dataset","analysis"),
        ("maintenance.write","Write maintenance record","maintenance"),
        ("calibration.write","Write calibration parameters","maintenance"),
        ("data.delete","Delete measurement data","measurement"),
        ("audit.export","Export audit logs","system"),
        ("maintenance.create","Create work order","maintenance"),("maintenance.close","Close work order","maintenance"),
        ("knowledge.write","Knowledge write","knowledge"),("ai.run","Run AI","ai"),("ai.admin","AI administration","ai"),("ai.feedback","AI feedback","ai"),
    ]
    for code,name,module in items:
        p=db.scalar(select(Permission).where(Permission.code==code))
        if p is None: db.add(Permission(code=code,name=name,module=module))
    db.flush()
    # 操作级权限按角色分配（P0，1.0.13）：只补授，不回收——已授过的权限
    # 可能是管理员手工改的，种子不覆盖。admin 角色恒为全部权限（见下）。
    _ROLE_OPERATION_PERMS: dict[str, tuple[str, ...]] = {
        # operator 仅 ack（+只读）；maintainer 可写标定 + 确认/解决报警。
        # audit.export 默认只在 admin 角色上（admin 恒为全部权限，见下）；
        # 审计角色由管理员自建后在“权限设置”里授 audit.export。
        # 安全报告 H-04：engineer 之前一个操作权限都没有——写接口一旦挂上
        # require_permission，engineer 会全被 403，所以这里按角色本意补授：
        # 全部业务操作权限，只留 data.delete（删数据）、audit.export（导审
        # 计）、ai.admin（模型管理）给 admin。maintainer 另加 maintenance.write
        #（维修记录/备件/SOP 本就是维修员的活）。
        "operator": ("device.read", "tag.read", "communication.read", "measurement.read", "alarm.ack"),
        "maintainer": ("device.read", "tag.read", "communication.read", "measurement.read",
                       "alarm.ack", "alarm.close", "maintenance.create", "maintenance.close",
                       "calibration.write", "maintenance.write"),
        "engineer": ("device.read", "device.write", "tag.read", "tag.write",
                     "communication.read", "communication.write",
                     "measurement.read", "measurement.write", "measurement.import",
                     "alarm.ack", "alarm.close", "alarm.rule.write", "alarm.write",
                     "calibration.write",
                     "maintenance.create", "maintenance.close", "maintenance.write",
                     "knowledge.write", "ai.run", "ai.feedback",
                     "asset.write", "lab.write", "template.write", "analysis.write"),
    }
    for role_code, codes in _ROLE_OPERATION_PERMS.items():
        role = db.scalar(select(Role).where(Role.code == role_code))
        if role is None:
            continue
        for code in codes:
            perm = db.scalar(select(Permission).where(Permission.code == code))
            if perm is None:
                continue
            exists = db.execute(select(RolePermission).where(
                RolePermission.role_id == role.id, RolePermission.permission_id == perm.id)).first()
            if not exists:
                db.add(RolePermission(role_id=role.id, permission_id=perm.id))
    db.flush()
    # 页面权限 page.<id>：新建时授予所有现有角色（升级前谁都能开所有页面，行为不变），
    # 之后由管理员在「系统设置 → 权限设置」里收紧；已存在的不再重复授予，免得覆盖管理员的修改。
    from app.services.access import PAGE_IDS, PAGE_PERM_PREFIX
    new_pages = []
    for pid in PAGE_IDS:
        code = PAGE_PERM_PREFIX + pid
        if db.scalar(select(Permission).where(Permission.code == code)) is None:
            perm = Permission(code=code, name=f"Page: {pid}", module="page")
            db.add(perm); new_pages.append(perm)
    db.flush()
    for perm in new_pages:
        for role in db.scalars(select(Role)).all():
            db.add(RolePermission(role_id=role.id, permission_id=perm.id))
    db.flush()
    admin=db.scalar(select(Role).where(Role.code=="admin"))
    if admin:
        for p in db.scalars(select(Permission)).all():
            exists=db.execute(select(RolePermission).where(RolePermission.role_id==admin.id,RolePermission.permission_id==p.id)).first()
            if not exists: db.add(RolePermission(role_id=admin.id,permission_id=p.id))
