"""Per-gateway ingest keys (security report H-03).

``POST /communication/ingest`` used to accept *any* logged-in user's Bearer
token, so every account that could log in could forge readings for *any*
gateway. Ingest is now authenticated with a per-gateway key instead:

* ``POST /gateways`` generates a key and returns it **once** in the response;
  only its SHA-256 hash is stored (``gateways.ingest_secret_hash``).
* ``POST /gateways/{id}/rotate-ingest-key`` issues a fresh key (old one dies).
* ``POST /communication/ingest`` requires the ``X-Gateway-Key`` header and
  verifies it against the hash of the gateway named in the body.

The plaintext key is never stored, never logged and never returned again —
an operator who loses it rotates the key. Gateways created before this
change (or via template/import/seed) have no key and cannot ingest until an
administrator rotates one for them.
"""
from __future__ import annotations

import hashlib
import hmac
import secrets

_KEY_ALPHABET_BYTES = 32  # token_urlsafe(32) -> 43 chars, ~256 bits


def new_ingest_key() -> str:
    """Generate a fresh per-gateway ingest key (plaintext, show once)."""
    return secrets.token_urlsafe(_KEY_ALPHABET_BYTES)


def hash_ingest_key(key: str) -> str:
    """SHA-256 hex of a key — the only thing ever stored."""
    return hashlib.sha256(key.encode("utf-8")).hexdigest()


def verify_ingest_key(key: str | None, stored_hash: str | None) -> bool:
    """Constant-time check of a presented key against a stored hash.

    ``False`` when there is no stored key (gateway predates H-03 / was never
    given one) or the presented key is missing — a missing key must never
    match an empty hash.
    """
    if not key or not stored_hash:
        return False
    presented = hashlib.sha256(key.encode("utf-8")).hexdigest()
    return hmac.compare_digest(presented, stored_hash)
