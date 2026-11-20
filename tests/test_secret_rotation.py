"""SECRET_KEY 轮换（安全报告 M-06）：旧密钥在轮换窗口内仍可验证/解密。"""
import json

import pytest

from app.core.config import settings
from app.core.security import (
    create_access_token,
    decode_access_token,
    hash_refresh_token,
    hash_refresh_token_candidates,
)
from app.deploy import conf
from app.deploy.paths import Layout
from app.services.crypto_util import decrypt_secret, encrypt_secret

OLD_KEY = "old-secret-key-for-rotation-test-0123456789abcdef"
NEW_KEY = "new-secret-key-for-rotation-test-0123456789abcdef"


@pytest.fixture(autouse=True)
def _restore_keys(monkeypatch):
    # 每个测试结束把 settings 的密钥恢复原值，避免污染其它测试。
    old, prev = settings.SECRET_KEY, settings.PREVIOUS_SECRET_KEY
    yield
    settings.SECRET_KEY = old
    settings.PREVIOUS_SECRET_KEY = prev


def _set_keys(current, previous=""):
    settings.SECRET_KEY = current
    settings.PREVIOUS_SECRET_KEY = previous


def test_access_token_signed_with_previous_key_still_valid():
    _set_keys(OLD_KEY)
    token = create_access_token(1)
    _set_keys(NEW_KEY, OLD_KEY)
    payload = decode_access_token(token)
    assert payload is not None and payload["sub"] == "1"
    # 新密钥签发的同样能解
    assert decode_access_token(create_access_token(2))["sub"] == "2"


def test_access_token_signed_with_previous_key_fails_without_it():
    _set_keys(OLD_KEY)
    token = create_access_token(1)
    _set_keys(NEW_KEY)  # 没有 PREVIOUS_SECRET_KEY
    assert decode_access_token(token) is None


def test_refresh_token_hash_candidates_cover_both_keys():
    _set_keys(NEW_KEY, OLD_KEY)
    candidates = hash_refresh_token_candidates("tok-abc")
    assert len(candidates) == 2
    assert hash_refresh_token("tok-abc") in candidates
    _set_keys(NEW_KEY)
    assert hash_refresh_token_candidates("tok-abc") == [hash_refresh_token("tok-abc")]


def test_fernet_decrypts_ciphertext_from_previous_key():
    _set_keys(OLD_KEY)
    token = encrypt_secret("vendor-password-123")
    _set_keys(NEW_KEY, OLD_KEY)
    assert decrypt_secret(token) == "vendor-password-123"
    # 新密钥加密的也能解
    assert decrypt_secret(encrypt_secret("another")) == "another"


def test_fernet_old_ciphertext_unreadable_after_rotation_window_closes():
    _set_keys(OLD_KEY)
    token = encrypt_secret("vendor-password-123")
    _set_keys(NEW_KEY)  # 轮换窗口已关闭
    with pytest.raises(Exception):
        decrypt_secret(token)


def test_ensure_secrets_rotate_preserves_previous_key(tmp_path):
    layout = Layout(root=tmp_path / "app")
    layout.config_dir.mkdir(parents=True, exist_ok=True)
    (layout.config_dir / "secrets.json").write_text(
        json.dumps({"SECRET_KEY": OLD_KEY}), encoding="utf-8"
    )
    data = conf.ensure_secrets(layout, rotate=True)
    assert data["PREVIOUS_SECRET_KEY"] == OLD_KEY
    assert data["SECRET_KEY"] != OLD_KEY
    assert len(data["SECRET_KEY"]) >= 32


def test_build_env_carries_previous_key(tmp_path):
    layout = Layout(root=tmp_path / "app")
    secrets = {"SECRET_KEY": NEW_KEY, "PREVIOUS_SECRET_KEY": OLD_KEY,
               "DB_PASSWORD": "x" * 20, "DB_SUPERUSER_PASSWORD": "y" * 20,
               "ADMIN_PASSWORD": "z" * 16}
    values = conf.build_env(layout, {"pg": {}}, secrets, port=5432, api_port=8000)
    assert values["SECRET_KEY"] == NEW_KEY
    assert values["PREVIOUS_SECRET_KEY"] == OLD_KEY
