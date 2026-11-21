"""A real, trained anomaly-detection model backing up the diagnosis rule pack.

The diagnosis rule pack (cores/ai/diagnosis_rules.json) is keyword matching, not a
model — and turning it into a genuine supervised classifier would need labeled fault
data (symptom -> confirmed root cause) that this system doesn't collect anywhere yet.

What CAN be trained without labels: an IsolationForest fitted directly on a device's
own measurement history for a component, which learns what "normal" looks like for
THAT device and flags statistically unusual recent readings. This is a real,
persisted (joblib) scikit-learn model — not a config file — and its verdict is
blended into the rule pack's diagnosis/confidence rather than replacing it.
"""
from __future__ import annotations

import logging
from pathlib import Path
from typing import Optional

logger = logging.getLogger("aims.anomaly")

MIN_TRAINING_POINTS = 20


def _model_path(device_id: int, component_name: str) -> Path:
    from app.core.config import settings

    safe = "".join(c if c.isalnum() else "_" for c in (component_name or "unknown"))
    d = settings.models_dir_path / "diagnosis"
    d.mkdir(parents=True, exist_ok=True)
    return d / f"device{device_id}_{safe}.joblib"


# --- 模型文件完整性（补丁 1.0.14-p1）------------------------------------
# joblib/pickle 反序列化等于执行代码：能写模型目录的人就能在服务进程里跑任意代码。
# 训练时用 HMAC-SHA256(SECRET_KEY) 对文件内容签名，写到同名 .sig；加载前先验签，
# 不通过就拒绝加载（不反序列化）。用 HMAC 而不是裸 SHA-256：只能写目录、
# 拿不到 SECRET_KEY 的攻击者无法同时伪造模型和签名。
_SIG_SUFFIX = ".sig"
_SIG_VERSION = "v1"


def _sig_path(path: Path) -> Path:
    return path.with_name(path.name + _SIG_SUFFIX)


def _keys() -> list[bytes]:
    from app.core.config import settings

    keys = [settings.SECRET_KEY]
    prev = getattr(settings, "PREVIOUS_SECRET_KEY", "") or ""
    if prev:
        keys.append(prev)  # 密钥轮换窗口内，用旧密钥签的模型仍可加载
    return [k.encode("utf-8") for k in keys if k]


def _digest(data: bytes, key: bytes) -> str:
    import hashlib
    import hmac

    return hmac.new(key, b"aims-anomaly-model\0" + data, hashlib.sha256).hexdigest()


def _write_signed(path: Path, data: bytes) -> None:
    """原子写入模型 + 签名：先写临时文件再 replace，崩溃不会留下半个模型。"""
    import os

    keys = _keys()
    if not keys:
        raise RuntimeError("SECRET_KEY 未配置，拒绝保存未签名模型")
    sig = f"{_SIG_VERSION}:{_digest(data, keys[0])}"
    for target, payload in ((path, data), (_sig_path(path), sig.encode("ascii"))):
        tmp = target.with_name(target.name + ".tmp")
        with open(tmp, "wb") as fh:
            fh.write(payload)
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp, target)


def _read_verified(path: Path) -> Optional[bytes]:
    """返回通过验签的模型字节；签名缺失/不符时返回 None 并告警。"""
    import hmac

    sig_file = _sig_path(path)
    if not sig_file.is_file():
        logger.warning("Anomaly model %s has no signature; refusing to load (retrain to regenerate)", path.name)
        return None
    try:
        ver, _, expected = sig_file.read_text(encoding="ascii").strip().partition(":")
    except (OSError, UnicodeDecodeError):
        logger.warning("Unreadable signature for anomaly model %s; refusing to load", path.name)
        return None
    data = path.read_bytes()
    if ver == _SIG_VERSION and any(hmac.compare_digest(_digest(data, k), expected) for k in _keys()):
        return data
    logger.error("SECURITY: anomaly model %s failed integrity check; refusing to load", path.name)
    return None


def is_trained(device_id: int, component_name: str) -> bool:
    return _model_path(device_id, component_name).is_file()


def train(device_id: int, component_name: str, values: list[float]) -> Optional[dict]:
    """Fit and persist an IsolationForest on this device+component's own history."""
    if len(values) < MIN_TRAINING_POINTS:
        return None
    try:
        import numpy as np
        import joblib
        from sklearn.ensemble import IsolationForest

        X = np.asarray(values, dtype=float).reshape(-1, 1)
        model = IsolationForest(n_estimators=150, contamination="auto", random_state=42)
        model.fit(X)
        import io

        path = _model_path(device_id, component_name)
        buf = io.BytesIO()
        joblib.dump(model, buf)
        _write_signed(path, buf.getvalue())
        logger.info("Trained anomaly model for device=%s component=%s on %d points", device_id, component_name, len(values))
        return {"trained_on": len(values), "path": str(path)}
    except Exception:
        logger.exception("Failed to train anomaly model for device=%s component=%s", device_id, component_name)
        return None


def score(device_id: int, component_name: str, recent_values: list[float]) -> Optional[dict]:
    """Returns anomaly severity for recent_values against the trained model for this
    device+component, or None if no model has been trained yet / scoring failed."""
    path = _model_path(device_id, component_name)
    if not path.is_file() or not recent_values:
        return None
    try:
        import numpy as np
        import joblib

        import io

        data = _read_verified(path)
        if data is None:
            return None  # 未签名或被篡改：按"未训练"处理，诊断回退到规则包
        model = joblib.load(io.BytesIO(data))
        X = np.asarray(recent_values, dtype=float).reshape(-1, 1)
        preds = model.predict(X)  # -1 = anomaly, 1 = normal
        anomaly_ratio = float((preds == -1).mean())
        return {
            "anomaly_ratio": round(anomaly_ratio, 3),
            "is_anomaly": anomaly_ratio > 0.3,
            "n_points": len(recent_values),
        }
    except Exception:
        logger.exception("Failed to score anomaly for device=%s component=%s", device_id, component_name)
        return None
