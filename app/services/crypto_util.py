"""Reversible encryption for secrets we must send back out (external vendor
site login passwords) — unlike user account passwords (app/core/security.py,
one-way bcrypt hash), the scraper has to hand the *plaintext* password back
to the login form on every sync, so it can't be a one-way hash.

密钥派生（AIMS 1.0 阶段 1，审计项 M-8）：单一 SECRET_KEY 以前同时派生 JWT
签名、refresh HMAC、Fernet 三种用途。这里改为 HKDF 派生 purpose 分离的
Fernet 子密钥（info=b"aims/fernet/v2"），并保留旧 SHA-256 派生作为解密
回退——已有厂商密码无需迁移即可继续解密，新密文一律用 v2。

密钥轮换（安全报告 M-06）：解密用 MultiFernet，依次试当前密钥的 v2、
旧密钥（PREVIOUS_SECRET_KEY）的 v2、旧 SHA-256 派生；加密永远只用当前
密钥的 v2。轮换后旧密钥加密的厂商密码仍可读，写回时自动升级为新密钥
密文（调用方重存一次即完成迁移）。
"""
from __future__ import annotations

import base64
import hashlib

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

from app.core.config import settings

_HKDF_INFO = b"aims/fernet/v2"


def _fernet_v2(key: str | None = None):
    from cryptography.fernet import Fernet

    key = HKDF(
        algorithm=hashes.SHA256(),
        length=32,
        salt=None,
        info=_HKDF_INFO,
    ).derive((key or settings.SECRET_KEY).encode("utf-8"))
    return Fernet(base64.urlsafe_b64encode(key))


def _fernet_legacy():
    from cryptography.fernet import Fernet

    key = hashlib.sha256(settings.SECRET_KEY.encode("utf-8")).digest()
    return Fernet(base64.urlsafe_b64encode(key))


def _multi_fernet():
    """解密用 Fernet 链：当前密钥 v2 → 旧密钥 v2（轮换窗口内）→ 旧 SHA-256
    派生。MultiFernet 按顺序试，第一个能解的胜出；encrypt 只用第一个。"""
    from cryptography.fernet import MultiFernet

    fernets = [_fernet_v2()]
    prev = (getattr(settings, "PREVIOUS_SECRET_KEY", "") or "").strip()
    if prev and prev != settings.SECRET_KEY:
        fernets.append(_fernet_v2(prev))
    fernets.append(_fernet_legacy())
    return MultiFernet(fernets)


def encrypt_secret(plain: str) -> str:
    return _multi_fernet().encrypt(plain.encode("utf-8")).decode("utf-8")


def decrypt_secret(token: str) -> str:
    # 旧版本（阶段 1 之前）写入的密文与旧密钥密文都在 MultiFernet 链里回退
    # 解密，升级后的实例仍能登录厂商平台，无需手工迁移数据。
    return _multi_fernet().decrypt(token.encode("utf-8")).decode("utf-8")
