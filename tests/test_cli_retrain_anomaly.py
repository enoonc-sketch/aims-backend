"""retrain-anomaly 命令（补丁 1.0.14-p1）。"""
from datetime import datetime, timedelta, timezone

import pytest

pytest.importorskip("sklearn")

from app.services import anomaly  # noqa: E402


@pytest.fixture
def setup(db_session, tmp_path, monkeypatch):
    from app.cli import __main__ as cli
    from app.core.config import settings
    from app.models.device import Device
    from app.models.measurement import Measurement

    monkeypatch.setattr(type(settings), "models_dir_path", property(lambda self: tmp_path), raising=False)
    monkeypatch.setattr(cli, "_session", lambda: db_session)
    monkeypatch.setattr(db_session, "close", lambda: None)

    dev = Device(device_code="GC-RETRAIN-1", name="GC-1")
    db_session.add(dev)
    db_session.flush()
    now = datetime.now(timezone.utc)
    for i in range(60):
        db_session.add(Measurement(time=now - timedelta(minutes=i), device_id=dev.id,
                                   component_name="CH4", value=10 + (i % 5) * 0.1, quality="good"))
    db_session.commit()
    return cli, dev


def _legacy(dev_id):
    p = anomaly._model_path(dev_id, "CH4")
    p.write_bytes(b"legacy-unsigned")
    return p


def test_dry_run_changes_nothing(setup):
    cli, dev = setup
    p = _legacy(dev.id)
    assert cli.main(["retrain-anomaly", "--dry-run"]) == 0
    assert p.read_bytes() == b"legacy-unsigned"
    assert not anomaly._sig_path(p).exists()


def test_retrains_and_signs_legacy_model(setup):
    cli, dev = setup
    p = _legacy(dev.id)
    assert cli.main(["retrain-anomaly"]) == 0
    assert anomaly._read_verified(p) is not None
    assert p.with_name(p.name + ".unsigned.bak").exists()
    assert anomaly.score(dev.id, "CH4", [10.0] * 10) is not None


def test_valid_models_skipped_unless_force(setup):
    cli, dev = setup
    anomaly.train(dev.id, "CH4", [10 + (i % 5) * 0.1 for i in range(60)])
    p = anomaly._model_path(dev.id, "CH4")
    before = p.stat().st_mtime_ns
    cli.main(["retrain-anomaly"])
    assert p.stat().st_mtime_ns == before
    cli.main(["retrain-anomaly", "--force"])
    assert anomaly._read_verified(p) is not None
