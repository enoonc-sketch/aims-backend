"""Shared download-mirror policy for AIMS model / core / engine downloads.

Why this module exists: the model's home hosts (huggingface.co, github.com,
cdn.jsdelivr.net, cdn.sheetjs.com) are slow or unreachable from inside
mainland China, which is where this app's downloads most often fail. Every
downloader in the codebase (``app/services/ai_cores.py`` for model/core
packs, ``app/services/engine_installer.py`` for the llama.cpp engine zips,
``scripts/download_cores.py`` for build-time bundling) used to keep its own
copy of the fallback rules. They now all go through here, so a new mirror
is added in exactly one place.

How it works
------------
* ``candidates(url, manifest_mirrors, config)`` returns the ordered list of
  URLs worth trying for one download: the primary URL, any manifest-declared
  mirrors (e.g. a ModelScope copy), and automatic host-based mirrors
  (huggingface.co -> hf-mirror.com, github.com -> ghproxy, jsdelivr <->
  unpkg). Each candidate carries a
  human-readable label ("ModelScope 镜像" …) so failures can say *which*
  source failed instead of failing silently.
* ``mode`` decides the order:
  - ``mirror_first`` (default): mirrors first, primary last — best inside
    China, where the primary host is usually the slow one;
  - ``auto``: primary first, mirrors as fallback (previous behaviour);
  - ``primary_only``: no mirrors at all.
* Configuration is *not* hardcoded: mode and mirror bases can be changed
  at runtime through the registered settings (``download.mirror_mode``,
  ``download.ghproxy_base``, ``download.hf_mirror_base`` — editable from
  the UI / PUT /system/settings/{key}), or overridden with the
  ``AIMS_DOWNLOAD_MIRROR_MODE`` / ``AIMS_DOWNLOAD_GHPROXY`` /
  ``AIMS_DOWNLOAD_HF_MIRROR`` environment variables (which win over the
  stored setting, so a build-time script or a desktop install can pin a
  mirror without touching the database).
"""
from __future__ import annotations

import logging
import os
import re
from dataclasses import dataclass
from typing import Optional
from urllib.parse import urlparse

logger = logging.getLogger("aims.download_mirrors")

MODE_AUTO = "auto"
MODE_MIRROR_FIRST = "mirror_first"
MODE_PRIMARY_ONLY = "primary_only"
MODES = (MODE_AUTO, MODE_MIRROR_FIRST, MODE_PRIMARY_ONLY)
MODE_LABELS = {
    MODE_AUTO: "自动（官方源优先，失败切镜像）",
    MODE_MIRROR_FIRST: "镜像优先（推荐，国内下载更快）",
    MODE_PRIMARY_ONLY: "仅官方源（不用任何镜像）",
}
DEFAULT_MODE = MODE_MIRROR_FIRST
DEFAULT_HF_MIRROR_BASE = "https://hf-mirror.com"
DEFAULT_GHPROXY_BASE = "https://ghproxy.cn"

ENV_MODE = "AIMS_DOWNLOAD_MIRROR_MODE"
ENV_HF_MIRROR = "AIMS_DOWNLOAD_HF_MIRROR"
ENV_GHPROXY = "AIMS_DOWNLOAD_GHPROXY"

SETTING_MODE = "download.mirror_mode"
SETTING_HF_MIRROR = "download.hf_mirror_base"
SETTING_GHPROXY = "download.ghproxy_base"

# Hosts whose release-asset downloads can be prefixed through a ghproxy-style
# proxy (``{proxy}/{original_url}``). api.github.com is deliberately NOT here:
# release listing is small JSON and ghproxy does not proxy the API.
GHPROXY_HOSTS = {
    "github.com",
    "raw.githubusercontent.com",
    "objects.githubusercontent.com",
    "release-assets.githubusercontent.com",
}

_JSDELIVR_RE = re.compile(r"^https://cdn\.jsdelivr\.net/npm/([^/]+@[^/]+)/(.+)$")
_UNPKG_RE = re.compile(r"^https://unpkg\.com/([^/]+@[^/]+)/(.+)$")


@dataclass(frozen=True)
class Candidate:
    """One URL worth trying, with a label for the UI / error messages."""

    url: str
    label: str
    kind: str  # "primary" | "manifest" | "mirror"


@dataclass
class MirrorConfig:
    mode: str = DEFAULT_MODE
    hf_mirror_base: str = DEFAULT_HF_MIRROR_BASE
    ghproxy_base: str = DEFAULT_GHPROXY_BASE


def normalize_mode(value: Optional[str]) -> str:
    """Unknown / empty mode falls back to the default instead of crashing
    the download — a bad stored value must never block model downloads."""
    if isinstance(value, str) and value.strip().lower() in MODES:
        return value.strip().lower()
    return DEFAULT_MODE


def _stored_setting(key: str) -> Optional[str]:
    """Read one persisted download setting; None when unset or unreadable
    (e.g. the build-time script runs without a database)."""
    try:
        from app.services import settings_registry

        value = settings_registry.runtime(key)
        if isinstance(value, str) and value.strip():
            return value.strip()
        return None
    except Exception:
        return None


def get_config(env: Optional[dict] = None) -> MirrorConfig:
    """Effective mirror config: env vars win, then persisted settings,
    then built-in defaults."""
    env = os.environ if env is None else env
    mode = env.get(ENV_MODE) or _stored_setting(SETTING_MODE) or DEFAULT_MODE
    hf_mirror = (
        env.get(ENV_HF_MIRROR)
        or _stored_setting(SETTING_HF_MIRROR)
        or DEFAULT_HF_MIRROR_BASE
    )
    ghproxy = (
        env.get(ENV_GHPROXY)
        or _stored_setting(SETTING_GHPROXY)
        or DEFAULT_GHPROXY_BASE
    )
    return MirrorConfig(
        mode=normalize_mode(mode),
        hf_mirror_base=hf_mirror.rstrip("/"),
        ghproxy_base=ghproxy.rstrip("/"),
    )


def label_for(url: str) -> str:
    """Short human-readable source label, e.g. 'hf-mirror.com 镜像'."""
    host = urlparse(url).hostname or url
    if host == "huggingface.co":
        return "huggingface.co 官方源"
    if host == "hf-mirror.com":
        return "hf-mirror.com 镜像"
    if host in ("modelscope.cn", "modelscope.com"):
        return "ModelScope 镜像"
    if host == "github.com":
        return "github.com 官方源"
    if host in ("raw.githubusercontent.com", "objects.githubusercontent.com",
                "release-assets.githubusercontent.com"):
        return "GitHub 官方源"
    if host == "api.github.com":
        return "GitHub API"
    if host == "cdn.jsdelivr.net":
        return "jsDelivr 官方源"
    if host == "unpkg.com":
        return "unpkg 镜像"
    if host == "cdn.sheetjs.com":
        return "SheetJS CDN 官方源"
    if host.endswith("ghproxy.cn") or "ghproxy" in host or "gh-proxy" in host:
        return f"{host} 镜像"
    return f"{host} 镜像" if "mirror" in host or "proxy" in host else f"{host} 官方源"


def _ghproxy_url(url: str, ghproxy_base: str) -> str:
    return f"{ghproxy_base}/{url}"


def mirror_variants(url: str, config: Optional[MirrorConfig] = None) -> list[str]:
    """Automatic mirror URLs for `url` (primary itself excluded). Empty when
    no mirror rule matches the host — the caller still tries the primary."""
    cfg = config or get_config()
    host = urlparse(url).hostname or ""

    if host == "huggingface.co":
        # Same repo/file layout, only the host changes — works with the
        # default hf-mirror.com and with any self-hosted HF mirror base.
        return [cfg.hf_mirror_base + url[len("https://huggingface.co"):]]

    if host in GHPROXY_HOSTS:
        return [_ghproxy_url(url, cfg.ghproxy_base)]

    m = _JSDELIVR_RE.match(url)
    if m:
        return [f"https://unpkg.com/{m.group(1)}/{m.group(2)}"]

    m = _UNPKG_RE.match(url)
    if m:
        return [f"https://cdn.jsdelivr.net/npm/{m.group(1)}/{m.group(2)}"]

    # NOTE — no rule for cdn.sheetjs.com: the only SheetJS entry (xlsx
    # 0.20.3) is not published on npm at all, so no npm mirror carries it
    # (verified 2026-11-24: jsDelivr, unpkg, bootcdn and staticfile all
    # 404 for xlsx@0.20.3; the primary cdn.sheetjs.com URL itself works).
    # That entry stays primary-only rather than trying known-dead mirrors.

    return []


def candidates(url: str, manifest_mirrors: Optional[list[str]] = None,
               config: Optional[MirrorConfig] = None) -> list[Candidate]:
    """All URLs worth trying for one download, in the order they should be
    tried under the configured mode. Deduplicated, order preserved."""
    cfg = config or get_config()
    primary = Candidate(url=url, label=label_for(url), kind="primary")
    manifest = [
        Candidate(url=m, label=label_for(m), kind="manifest")
        for m in (manifest_mirrors or [])
    ]
    auto = [
        Candidate(url=m, label=label_for(m), kind="mirror")
        for m in mirror_variants(url, cfg)
    ]

    if cfg.mode == MODE_PRIMARY_ONLY:
        ordered = [primary]
    elif cfg.mode == MODE_MIRROR_FIRST:
        ordered = [*manifest, *auto, primary]
    else:  # auto: primary first, mirrors as fallback
        ordered = [primary, *manifest, *auto]

    seen: set[str] = set()
    out: list[Candidate] = []
    for c in ordered:
        if c.url not in seen:
            seen.add(c.url)
            out.append(c)
    return out


def candidate_urls(url: str, manifest_mirrors: Optional[list[str]] = None,
                   config: Optional[MirrorConfig] = None) -> list[str]:
    """Plain-URL form of :func:`candidates` (for callers that only need URLs)."""
    return [c.url for c in candidates(url, manifest_mirrors, config)]


def describe(config: Optional[MirrorConfig] = None) -> dict:
    """Mirror policy summary for the UI / API: current mode, available
    modes, configured mirror bases, and the host rules in effect."""
    cfg = config or get_config()
    return {
        "mode": cfg.mode,
        "modes": [{"id": m, "label": MODE_LABELS[m]} for m in MODES],
        "hf_mirror_base": cfg.hf_mirror_base,
        "ghproxy_base": cfg.ghproxy_base,
        "rules": [
            {"host": "huggingface.co", "mirror": cfg.hf_mirror_base,
             "label": "HuggingFace 模型 → hf-mirror"},
            {"host": "github.com / raw.githubusercontent.com / objects.githubusercontent.com",
             "mirror": cfg.ghproxy_base, "label": "GitHub 发布/文件 → ghproxy 代理"},
            {"host": "cdn.jsdelivr.net", "mirror": "unpkg.com",
             "label": "jsDelivr ↔ unpkg 互为镜像（仅限 npm 包内真实存在的文件；jsDelivr 现场生成的 .min.js 在 unpkg 上没有，会快速 404 后继续试下一个源）"},
            {"host": "manifest mirrors", "mirror": "ModelScope 等",
             "label": "清单里声明的镜像（ModelScope）优先于自动镜像"},
            {"host": "cdn.sheetjs.com", "mirror": "（无）",
             "label": "xlsx 0.20.3 未发布到 npm，jsDelivr/unpkg/bootcdn/staticfile 均无此版本，暂无可用镜像，走官方源"},
        ],
    }
