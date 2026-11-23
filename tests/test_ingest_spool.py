"""阶段 F：ingest 本地缓冲（落库失败转缓冲 + 重放幂等）测试。"""
from datetime import datetime, timedelta, timezone

import pytest
from sqlalchemy import delete, func, select
from sqlalchemy.orm import sessionmaker

from app.models.device import Device, DeviceComponent, DeviceModel
from app.models.measurement import Measurement
from app.services import ingest_spool

API = "/api/v1"


@pytest.fixture()
def spool_env(tmp_path, monkeypatch):
    monkeypatch.setenv("AIMS_INGEST_SPOOL_PATH", str(tmp_path / "spool.db"))
    return tmp_path


def _make_device(db_session, code="SPOOL-1"):
    model = DeviceModel(model_name="GC-SPOOL", manufacturer="ACME", analyzer_type="GC")
    db_session.add(model)
    db_session.flush()
    device = Device(device_code=code, name=f"{code} 分析仪", model_id=model.id)
    db_session.add(device)
    db_session.flush()
    return device


def _rows(device_id, n=3, start=None):
    start = start or (datetime.now(timezone.utc) - timedelta(minutes=n))
    return [
        Measurement(time=start + timedelta(minutes=i), device_id=device_id,
                    component_name="Methane", value=10.0 + i, quality="good")
        for i in range(n)
    ]


def _count(db, device_id):
    return db.scalar(select(func.count()).select_from(Measurement).where(
        Measurement.device_id == device_id))


def _cleanup(factory, device_id):
    # replay/runner 用独立 session commit，会把 conftest 的外层事务一并提交，
    # 测试数据会留到会话级内存库里——这里把本测试建的设备/模型/fixture 用户
    # 全部清掉，避免污染后续测试（test_user 的唯一用户名约束）。
    from app.models.system import RefreshToken, User, UserRole

    db = factory()
    try:
        db.execute(delete(Measurement).where(Measurement.device_id == device_id))
        db.execute(delete(DeviceComponent).where(DeviceComponent.device_id == device_id))
        dev = db.get(Device, device_id)
        model_id = dev.model_id if dev is not None else None
        if dev is not None:
            db.delete(dev)
        db.flush()
        if model_id is not None:
            model = db.get(DeviceModel, model_id)
            if model is not None:
                db.delete(model)
        fixture_user = db.scalar(select(User).where(User.username == "test-fixture-user"))
        if fixture_user is not None:
            db.execute(delete(UserRole).where(UserRole.user_id == fixture_user.id))
            db.execute(delete(RefreshToken).where(RefreshToken.user_id == fixture_user.id))
            db.delete(fixture_user)
        db.commit()
    finally:
        db.close()


def test_spool_and_replay_idempotent(spool_env, engine, db_session):
    factory = sessionmaker(bind=engine, future=True)
    device = _make_device(db_session)
    try:
        rows = _rows(device.id, n=3)
        assert ingest_spool.spool_rows("GW-SPOOL", rows, backfill=False) == 3
        assert ingest_spool.pending_count() == 1

        out = ingest_spool.replay_spool(db_factory=factory)
        assert out["replayed_batches"] == 1 and out["replayed_rows"] == 3
        assert out["remaining"] == 0
        db = factory()
        try:
            assert _count(db, device.id) == 3
        finally:
            db.close()

        # 同一批再缓冲再重放：upsert 幂等，不产生重复行
        ingest_spool.spool_rows("GW-SPOOL", rows, backfill=False)
        out2 = ingest_spool.replay_spool(db_factory=factory)
        assert out2["replayed_batches"] == 1
        db = factory()
        try:
            assert _count(db, device.id) == 3
        finally:
            db.close()
    finally:
        _cleanup(factory, device.id)


def test_ingest_failure_spools_then_replays(spool_env, engine, client, db_session, monkeypatch):
    """ingest 处理抛错时整批转本地缓冲（200 + spooled），恢复后重放落库。"""
    from app.services import data_chain

    factory = sessionmaker(bind=engine, future=True)
    model = DeviceModel(model_name="GC-SPOOL2", manufacturer="ACME", analyzer_type="GC")
    db_session.add(model)
    db_session.flush()
    device = client.post(f"{API}/devices", json={
        "device_code": "SPOOL-2", "name": "SPOOL-2 分析仪", "model_id": model.id}).json()
    gw = client.post(f"{API}/gateways", json={"gateway_code": "GW-SPOOL-2", "name": "GW-SPOOL-2"}).json()
    key = gw["ingest_key"]
    tag = client.post(f"{API}/devices/{device['id']}/components", json={
        "component_name": "Methane", "unit": "%", "low_limit": 0, "high_limit": 100,
        "gateway_code": "GW-SPOOL-2", "tag_address": "40001"})
    assert tag.status_code == 201, tag.text

    def _boom(*_a, **_k):
        raise RuntimeError("simulated DB write failure")

    _orig_process = data_chain.process_readings
    monkeypatch.setattr(data_chain, "process_readings", _boom)
    start = datetime.now(timezone.utc) - timedelta(minutes=2)
    pts = [{"tag_address": "40001", "value": 5.0 + i,
            "time": (start + timedelta(minutes=i)).isoformat(), "quality": "good"}
           for i in range(2)]
    r = client.post(f"{API}/communication/ingest",
                    json={"gateway_code": "GW-SPOOL-2", "points": pts},
                    headers={"X-Gateway-Key": key})
    assert r.status_code == 200, r.text
    body = r.json()
    assert body["spooled"] == 2 and body["accepted"] == 0
    assert ingest_spool.pending_count() == 1

    monkeypatch.setattr(data_chain, "process_readings", _orig_process)
    out = ingest_spool.replay_spool(db_factory=factory)
    assert out["replayed_rows"] == 2 and out["remaining"] == 0
    db = factory()
    try:
        assert _count(db, device["id"]) == 2
    finally:
        db.close()
        _cleanup(factory, device["id"])
