"""异常检测模型完整性校验（补丁 1.0.14-p1）。"""
import pickle

import pytest

pytest.importorskip("sklearn")
pytest.importorskip("joblib")

from app.services import anomaly  # noqa: E402

VALUES = [10.0 + (i % 5) * 0.1 for i in range(60)]


@pytest.fixture(autouse=True)
def _models_dir(tmp_path, monkeypatch):
    from app.core.config import settings
    monkeypatch.setattr(type(settings), "models_dir_path", property(lambda self: tmp_path), raising=False)
    yield tmp_path


def test_train_writes_signature_and_scores():
    assert anomaly.train(1, "CH4", VALUES)
    path = anomaly._model_path(1, "CH4")
    assert anomaly._sig_path(path).is_file()
    assert anomaly.score(1, "CH4", VALUES[:10]) is not None


def test_tampered_model_is_not_deserialized(monkeypatch):
    anomaly.train(1, "CH4", VALUES)
    path = anomaly._model_path(1, "CH4")

    class Evil:
        def __reduce__(self):
            return (pytest.fail, ("被篡改的模型被反序列化了",))

    path.write_bytes(pickle.dumps(Evil()))
    assert anomaly.score(1, "CH4", VALUES[:10]) is None


def test_missing_signature_refused():
    anomaly.train(1, "CH4", VALUES)
    path = anomaly._model_path(1, "CH4")
    anomaly._sig_path(path).unlink()
    assert anomaly.score(1, "CH4", VALUES[:10]) is None


def test_forged_plain_sha256_refused():
    import hashlib
    anomaly.train(1, "CH4", VALUES)
    path = anomaly._model_path(1, "CH4")
    path.write_bytes(path.read_bytes() + b"x")
    anomaly._sig_path(path).write_text("v1:" + hashlib.sha256(path.read_bytes()).hexdigest())
    assert anomaly.score(1, "CH4", VALUES[:10]) is None


def test_previous_secret_key_still_accepted(monkeypatch):
    from app.core.config import settings
    anomaly.train(1, "CH4", VALUES)
    old = settings.SECRET_KEY
    monkeypatch.setattr(settings, "PREVIOUS_SECRET_KEY", old, raising=False)
    monkeypatch.setattr(settings, "SECRET_KEY", "n" * 48, raising=False)
    assert anomaly.score(1, "CH4", VALUES[:10]) is not None
