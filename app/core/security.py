"""Password hashing, password policy and token helpers.

Hard rules (no fallbacks, in any environment):
  * Passwords are hashed with bcrypt ONLY. If `bcrypt` is missing the app fails
    to import instead of silently degrading to a weak scheme.
  * There is no SHA-256 (or any other) password fallback, and legacy
    "sha256$..." hashes are never accepted.
  * JWTs are always signed (HS256 via PyJWT) and always verified. There is
    no unsigned/"demo." token format. Missing PyJWT fails the import.
  * Access tokens are short lived; long sessions use rotating refresh tokens
    (opaque random strings, stored only as keyed digests in the database).
"""
from __future__ import annotations

import hashlib
import hmac
import re
import secrets
import uuid
from datetime import datetime, timedelta, timezone
from typing import Any, Optional

import bcrypt as _bcrypt                      # required — ImportError is intentional
import jwt as pyjwt                           # required — ImportError is intentional
# 审计项 M-11：python-jose 已停止维护（CVE-2024-33663/33664 修复不完整，
# CVE-2026-85394 无修复版本），迁移到 PyJWT。本项目只签发/校验 HS256 对称
# 令牌，两个库 API 差异集中在 decode_access_token 一处。
from jwt import PyJWTError

from app.core.config import settings

_JWT_ALGORITHM = "HS256"
_RESERVED_CLAIMS = {"sub", "type", "iat", "nbf", "exp", "iss", "aud", "jti"}

# ---------------------------------------------------------------------------
# Password policy
# ---------------------------------------------------------------------------
PASSWORD_MIN_LENGTH = 12
PASSWORD_MAX_BYTES = 72  # bcrypt input limit; we reject instead of silently truncating

_COMMON_PASSWORDS = {
    "password", "password1", "password123", "123456789012", "qwertyuiop12",
    "admin", "admin123", "administrator", "letmein", "welcome", "iloveyou",
    "changeme", "change-me", "aims", "aims123", "sys123", "op123", "maint123",
    "passw0rd", "p@ssw0rd", "1q2w3e4r5t6y", "abc123456789",
}


def validate_password_strength(password: str, username: str | None = None) -> None:
    """Raise ValueError with a human readable reason if `password` is unacceptable."""
    if not isinstance(password, str) or not password:
        raise ValueError("Password is required")
    if len(password.encode("utf-8")) > PASSWORD_MAX_BYTES:
        raise ValueError(f"Password must be at most {PASSWORD_MAX_BYTES} bytes")
    if len(password) < PASSWORD_MIN_LENGTH:
        raise ValueError(f"Password must be at least {PASSWORD_MIN_LENGTH} characters")
    low = password.lower()
    if low in _COMMON_PASSWORDS or re.sub(r"[\d\W_]+", "", low) in _COMMON_PASSWORDS:
        raise ValueError("Password is too common")
    if username and len(username) >= 3 and username.lower() in low:
        raise ValueError("Password must not contain the username")
    if len(set(password)) < 6:
        raise ValueError("Password is too repetitive")
    classes = sum(
        bool(re.search(p, password))
        for p in (r"[a-z]", r"[A-Z]", r"\d", r"[^A-Za-z0-9]")
    )
    if classes < 3:
        raise ValueError("Password must mix at least 3 of: lowercase, uppercase, digits, symbols")


def uses_default_password(username: str, plaintext_password: str | None) -> bool:
    """账号是否仍在使用开发默认口令。

    只在调用方已验证过口令的前提下用明文判定（登录时刚验过明文，见 auth.login
    的栓住逻辑）：其它账号直接 False，生产环境恒为 False。检测本身走
    app.deploy.conf.is_default_admin_password（固定盐 SHA-256 摘要比对），
    源码不再存放任何默认口令明文。注意：这里不能拿存储的 bcrypt 哈希来判定
    （bcrypt 加盐后无法与摘要比对），所以“是否默认口令”只在登录那一刻判定
    并栓到 user.must_change_password 列上（见 deps.user_must_change_password）；
    其余路径一律只读该列。
    移植自 fix-3（原版只认 admin/admin；这里同时覆盖 1.0.13 的默认口令与遗留值）。"""
    from app.deploy.conf import is_default_admin_password

    if not settings.dev_admin_allowed:
        return False
    # 补丁 1.0.14-p1：测试环境默认账号 admin/admin（TEST_ADMIN_DEFAULT，仅本机 + 非生产）不算"待改默认口令"。
    # 测试账号的口令与用户名相同（见 deps.TEST_ADMIN_PASSWORD），用这一关系判定，不写口令字面值。
    if settings.test_admin_active and username == "admin" and plaintext_password == username:
        return False
    # Security report H-01: the forced-change gate is unconditional now; the old
    # DEV_ADMIN_FORCE_PASSWORD_CHANGE=false opt-out has been removed.
    if username != (settings.DEV_ADMIN_USERNAME.strip() or "admin"):
        return False
    return bool(plaintext_password) and is_default_admin_password(plaintext_password)


def is_common_password_hash(hashed_password: str) -> bool:
    """存储的 bcrypt 哈希是否对应弱口令表（_COMMON_PASSWORDS）中的任意一个。

    供启动时的旧演示账号清理使用（见 app.db.init_db._disable_legacy_demo_accounts）：
    旧版演示账号的口令若仍是公开的弱口令，应当在启动时停用；判定必须拿存储的
    哈希逐一校验——源码里不能再放这些口令的明文，所以用弱口令表作候选集
    （它本来就是口令强度策略的拒绝表，五个旧演示口令都在其中）。候选集不大
    （二十余个），且只对少数几个遗留用户名逐个校验，启动成本可忽略。
    """
    if not hashed_password:
        return False
    return any(verify_password(pw, hashed_password) for pw in _COMMON_PASSWORDS)


def is_dev_default_credential(username: str, password: str) -> bool:
    """True only for the explicitly allowed development administrator.

    The password must be either the primary default (detected via its salted
    hash, see conf.is_primary_default_admin_password — only that one pair is
    exempt from the strength policy) or the value an operator explicitly set
    in DEV_ADMIN_PASSWORD. Other legacy defaults do NOT count here (they are
    still recognised by conf.is_default_admin_password for provisioning and
    by uses_default_password for the forced-change latch). The exemption is
    for first-run bootstrap / `python -m app.cli` only: it is never accepted
    by the HTTP API (change-password / user creation still enforce the policy)
    and is always False in production.
    """
    from app.deploy.conf import is_primary_default_admin_password

    if not settings.dev_admin_allowed:
        return False
    if username != (settings.DEV_ADMIN_USERNAME.strip() or "admin"):
        return False
    if settings.DEV_ADMIN_PASSWORD and password == settings.DEV_ADMIN_PASSWORD:
        return True
    return bool(password) and is_primary_default_admin_password(password)


# ---------------------------------------------------------------------------
# Password hashing (bcrypt only)
# ---------------------------------------------------------------------------
def hash_password(plain: str) -> str:
    data = plain.encode("utf-8")
    if len(data) > PASSWORD_MAX_BYTES:
        raise ValueError(f"Password must be at most {PASSWORD_MAX_BYTES} bytes")
    return _bcrypt.hashpw(data, _bcrypt.gensalt(rounds=12)).decode("ascii")


def verify_password(plain: str, hashed: str) -> bool:
    """Constant-time bcrypt check. Anything that is not a bcrypt hash is rejected
    (this includes legacy 'sha256$...' values — those accounts must be reset)."""
    if not plain or not hashed or not hashed.startswith("$2"):
        return False
    data = plain.encode("utf-8")
    if len(data) > PASSWORD_MAX_BYTES:
        return False
    try:
        return _bcrypt.checkpw(data, hashed.encode("utf-8"))
    except (ValueError, TypeError):
        return False


_DUMMY_HASH: str | None = None


def burn_password_check(plain: str) -> None:
    """Spend the same time as a real verification (used for unknown usernames so
    response timing does not reveal which accounts exist)."""
    global _DUMMY_HASH
    if _DUMMY_HASH is None:
        _DUMMY_HASH = hash_password(secrets.token_urlsafe(16))
    verify_password(plain, _DUMMY_HASH)


# ---------------------------------------------------------------------------
# Access tokens (signed JWT)
# ---------------------------------------------------------------------------
def _signing_keys() -> list[str]:
    """轮换窗口内的签名密钥：当前 SECRET_KEY 在前，旧密钥在后。
    安全报告 M-06：只保留一代旧密钥；新令牌一律用当前密钥签发。"""
    keys = [settings.SECRET_KEY]
    prev = (getattr(settings, "PREVIOUS_SECRET_KEY", "") or "").strip()
    if prev and prev != settings.SECRET_KEY:
        keys.append(prev)
    return keys


def _access_minutes() -> int:
    """高级设置可在运行时覆盖访问令牌有效期（补丁 1.0.14-p1）；读不到时用环境变量。"""
    try:
        from app.services.settings_registry import runtime
        return int(runtime("security.access_token_minutes"))
    except Exception:  # noqa: BLE001
        return int(settings.ACCESS_TOKEN_EXPIRE_MINUTES)


def create_access_token(subject: str | int, extra: Optional[dict[str, Any]] = None) -> str:
    now = datetime.now(timezone.utc)
    payload: dict[str, Any] = {
        "sub": str(subject),
        "type": "access",
        "iat": now,
        "nbf": now,
        "exp": now + timedelta(minutes=_access_minutes()),
        "iss": settings.JWT_ISSUER,
        "aud": settings.JWT_AUDIENCE,
        "jti": uuid.uuid4().hex,
    }
    for k, v in (extra or {}).items():
        if k not in _RESERVED_CLAIMS:
            payload[k] = v
    return pyjwt.encode(payload, settings.SECRET_KEY, algorithm=_JWT_ALGORITHM)


def decode_access_token(token: str) -> Optional[dict[str, Any]]:
    """Return verified claims of a valid *access* token, else None."""
    if not token or token.count(".") != 2:
        return None
    payload = None
    for key in _signing_keys():
        try:
            # PyJWT options 语义：require=[...] 强制令牌必须携带这些声明；
            # algorithms 显式钉死 HS256，杜绝 alg=none / RS-HS 混淆。
            payload = pyjwt.decode(
                token,
                key,
                algorithms=[_JWT_ALGORITHM],
                audience=settings.JWT_AUDIENCE,
                issuer=settings.JWT_ISSUER,
                options={
                    "require": ["exp", "iat", "nbf", "sub", "iss", "aud", "jti"],
                },
            )
            break
        except (PyJWTError, ValueError):
            continue
    if payload is None:
        return None
    if payload.get("type") != "access":
        return None
    return payload


# ---------------------------------------------------------------------------
# Refresh tokens (opaque, rotated, stored hashed)
# ---------------------------------------------------------------------------
def generate_refresh_token() -> str:
    return secrets.token_urlsafe(48)


def hash_refresh_token(token: str) -> str:
    """Keyed digest (HMAC-SHA256) of a high-entropy random token. This is NOT a
    password hash: the input has 384 bits of entropy so a fast keyed digest is the
    correct primitive, and a database leak alone cannot be used to mint tokens."""
    return hmac.new(settings.SECRET_KEY.encode("utf-8"), token.encode("utf-8"), hashlib.sha256).hexdigest()


def hash_refresh_token_candidates(token: str) -> list[str]:
    """轮换窗口内的 refresh token 哈希候选：当前密钥在前，旧密钥在后。
    安全报告 M-06：旧密钥签发的 refresh token 在轮换后仍能查到（命中后
    刷新流程会签发新密钥下的新 token，旧 token 单次使用即吊销）。"""
    candidates = [hash_refresh_token(token)]
    prev = (getattr(settings, "PREVIOUS_SECRET_KEY", "") or "").strip()
    if prev and prev != settings.SECRET_KEY:
        candidates.append(
            hmac.new(prev.encode("utf-8"), token.encode("utf-8"), hashlib.sha256).hexdigest()
        )
    return candidates
