"""Load open-source AI cores (diagnosis rules, health weights, prompts) from vendor dir,
and — the newer bit — download/persist those same cores (plus the Data Analysis JS libs)
into the database so the frontend can list and fetch "downloaded models" straight from
the DB instead of only from disk.
"""
from __future__ import annotations

import json
import logging
from datetime import datetime, timezone
from functools import lru_cache
from pathlib import Path
from typing import Any, Optional

logger = logging.getLogger("aims.ai_cores")


def _vendor_candidates() -> list[Path]:
    import sys
    out: list[Path] = []
    if getattr(sys, "frozen", False):
        out.append(Path(sys.executable).parent / "cores" / "vendor")
        out.append(Path(sys.executable).parent / "vendor")
        if hasattr(sys, "_MEIPASS"):
            out.append(Path(sys._MEIPASS) / "cores" / "vendor")
    # source tree
    here = Path(__file__).resolve().parent.parent.parent
    out.append(here / "cores" / "vendor")
    out.append(here / "cores" / "ai")  # fallback: raw packs before copy
    out.append(Path.cwd() / "cores" / "vendor")
    out.append(Path.cwd() / "cores" / "ai")
    return out


def find_core_file(*relative: str) -> Optional[Path]:
    rel = Path(*relative)
    for base in _vendor_candidates():
        # try ai/ subfolder and flat
        for cand in (base / rel, base / "ai" / rel.name if rel.name else base, base / rel.name):
            if cand.is_file():
                return cand
    return None


@lru_cache(maxsize=8)
def load_json_core(name: str) -> dict[str, Any]:
    """Load diagnosis_rules.json / health_weights.json / etc."""
    path = find_core_file("ai", name) or find_core_file(name)
    if path is None:
        logger.warning("AI core not found: %s", name)
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        logger.info("Loaded AI core %s from %s", name, path)
        return data
    except Exception as e:
        logger.exception("Failed loading AI core %s: %s", name, e)
        return {}


def match_diagnosis(symptom: str, component_name: str) -> dict[str, Any]:
    pack = load_json_core("diagnosis_rules.json")
    rules = pack.get("rules") or []
    symptom_l = (symptom or "").lower()
    comp_l = (component_name or "").lower()

    best = None
    best_score = -1
    for rule in rules:
        score = 0
        for s in rule.get("symptoms") or []:
            if s.lower() in symptom_l or symptom_l in s.lower():
                score += 2
        comps = rule.get("components") or ["*"]
        if "*" in comps:
            score += 1
        else:
            for c in comps:
                if c.lower() in comp_l or comp_l in c.lower():
                    score += 3
        if score > best_score:
            best_score = score
            best = rule

    if best is None or best_score <= 0:
        default = pack.get("default") or {}
        return {
            "diagnosis": default.get("diagnosis", "No matching rule in AI core pack."),
            "confidence": float(default.get("confidence", 0.4)),
            "recommendation": default.get("recommendation", ""),
            "rule_id": None,
            "severity": None,
            "core": pack.get("name", "diagnosis_rules"),
        }

    diagnosis_text = best.get("diagnosis", "")
    severity = best.get("severity")
    if severity == "high":
        diagnosis_text = f"[HIGH SEVERITY] {diagnosis_text}"

    return {
        "diagnosis": diagnosis_text,
        "confidence": float(best.get("confidence", 0.7)),
        "recommendation": best.get("recommendation", ""),
        "rule_id": best.get("id"),
        "severity": severity,
        "core": pack.get("name", "diagnosis_rules"),
    }


def health_penalties() -> dict[str, Any]:
    pack = load_json_core("health_weights.json")
    return pack or {
        "base_score": 100,
        "penalties": {
            "active_alarm_warning": 5,
            "active_alarm_critical": 15,
            "device_status_warning": 10,
            "device_status_fault": 25,
            "device_status_offline": 20,
            "low_data_availability": 8,
            "trained_anomaly_detected": 12,
        },
        "min_expected_points_24h": 4,
    }


def prompts() -> dict[str, Any]:
    return load_json_core("rag_prompts.json") or {}


def prediction_config() -> dict[str, Any]:
    return load_json_core("prediction_baseline.json") or {
        "model": "linear_extrapolation",
        "default_horizon_hours": 24,
        "min_points": 3,
    }


def _repo_root() -> Path:
    return Path(__file__).resolve().parent.parent.parent


# Hardcoded copy of cores/manifest.json's content, used only if the manifest file
# itself can't be found anywhere (e.g. an EXE build that forgot to bundle it).
# This guarantees the AI Center > Models tab is never empty.
_FALLBACK_MANIFEST: list[dict[str, Any]] = [
    {"id": "xlsx", "name": "SheetJS Community Edition (xlsx)", "license": "Apache-2.0",
     "homepage": "https://github.com/SheetJS/sheetjs",
     "url": "https://cdn.sheetjs.com/xlsx-0.20.3/package/dist/xlsx.full.min.js",
     "filename": "xlsx.full.min.js", "purpose": "Parse .xlsx/.xls for Data Analysis import",
     "sha256": "cc015130aa8521e7f088f88898eba949ccdcbfb38df0bd129b44b7273c3a6f41"},
    {"id": "chartjs", "name": "Chart.js", "license": "MIT",
     "homepage": "https://www.chartjs.org/",
     "url": "https://cdn.jsdelivr.net/npm/chart.js@4.4.1/dist/chart.umd.min.js",
     "filename": "chart.umd.min.js", "purpose": "Trend / curve charts on Data Analysis page",
     "sha256": "d2af8974e95271638772e9e9524db5b9a6f58d6ec2d5d781400447b4a31c681e"},
    {"id": "chartjs-adapter-date", "name": "chartjs-adapter-date-fns", "license": "MIT",
     "homepage": "https://github.com/chartjs/chartjs-adapter-date-fns",
     "url": "https://cdn.jsdelivr.net/npm/chartjs-adapter-date-fns@3.0.0/dist/chartjs-adapter-date-fns.bundle.min.js",
     "filename": "chartjs-adapter-date-fns.bundle.min.js", "purpose": "Time axis for Chart.js",
     "sha256": "ea7ab30d26c38dcf1f2d26bb43e73a94537b58f1906f55e1a546dd09321b5615"},
    {"id": "ai-diagnosis-rules", "name": "Analyzer Diagnosis Rule Pack", "license": "MIT",
     "homepage": "local://cores/ai/diagnosis_rules.json", "url": "local://cores/ai/diagnosis_rules.json",
     "filename": "ai/diagnosis_rules.json", "purpose": "Offline fault diagnosis rules for AI Center",
     "sha256": "5fa76c56334605c48332f7ab8e21565b66719f2b31ba046e6a7e1ba3f612b680"},
    {"id": "ai-health-weights", "name": "Health Score Weight Pack", "license": "MIT",
     "homepage": "local://cores/ai/health_weights.json", "url": "local://cores/ai/health_weights.json",
     "filename": "ai/health_weights.json", "purpose": "Configurable penalties for device health scoring",
     "sha256": "940e3e96cda4f3fd44116bc46d8b410e21b709f7666f1e1c9db7555887f3173d"},
    {"id": "ai-rag-prompts", "name": "RAG / Chat Prompt Pack", "license": "MIT",
     "homepage": "local://cores/ai/rag_prompts.json", "url": "local://cores/ai/rag_prompts.json",
     "filename": "ai/rag_prompts.json", "purpose": "System prompts for RAG and offline chat",
     "sha256": "df1ffcd82ecbd89895b81e9c0265ddc91eb07142af1e479220fa2afa41b93ac7"},
    {"id": "ai-prediction-baseline", "name": "Linear Baseline Prediction Core", "license": "MIT",
     "homepage": "local://cores/ai/prediction_baseline.json", "url": "local://cores/ai/prediction_baseline.json",
     "filename": "ai/prediction_baseline.json", "purpose": "Open baseline time-series extrapolation config",
     "sha256": "72f2f90b55ae1771c76a92d6b4387a1573042e8c8541540739e85145f44f7aee"},
]


def _manifest_candidates() -> list[Path]:
    """Every place manifest.json could plausibly live — mirrors _vendor_candidates()
    so this also works from a frozen/EXE build, not just the source tree."""
    import sys
    out: list[Path] = []
    if getattr(sys, "frozen", False):
        out.append(Path(sys.executable).parent / "cores" / "manifest.json")
        out.append(Path(sys.executable).parent / "manifest.json")
        if hasattr(sys, "_MEIPASS"):
            out.append(Path(sys._MEIPASS) / "cores" / "manifest.json")
    out.append(_repo_root() / "cores" / "manifest.json")
    out.append(Path.cwd() / "cores" / "manifest.json")
    for vendor_dir in _vendor_candidates():
        out.append(vendor_dir / "manifest.json")
        out.append(vendor_dir.parent / "manifest.json")
    return out


def load_manifest() -> list[dict[str, Any]]:
    """The full list of downloadable cores/models (AI rule packs + Data Analysis JS libs).
    Not cached, so fixing/adding the manifest file doesn't require a restart to notice —
    and falls back to a hardcoded copy if the file can't be found anywhere, so this list
    is never empty."""
    for path in _manifest_candidates():
        if path.is_file():
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
                cores = data.get("cores") or []
                if cores:
                    return cores
            except Exception:
                logger.exception("Failed to read cores manifest: %s", path)
    logger.warning("cores/manifest.json not found in any candidate location — using built-in fallback list")
    return _FALLBACK_MANIFEST


def get_manifest_entry(core_id: str) -> Optional[dict[str, Any]]:
    for entry in load_manifest():
        if entry.get("id") == core_id:
            return entry
    return None


def _assert_allowed_download_host(url: str) -> None:
    """安全报告 M-01：下载只允许 manifest 白名单里的 host。manifest 是安装包
    内文件、管理员可写，运行时也不得拼接出白名单之外的 host——否则一次
    manifest 篡改或镜像投毒就能把下载引到任意服务器。
    回环地址（127.0.0.0/8、::1、localhost）例外：只能是本机提供的服务，
    不构成远程投毒面；测试的本地文件服务器与局域网开发调试都靠它。"""
    from urllib.parse import urlparse

    host = (urlparse(url).hostname or "").lower()
    if host in ("localhost", "::1") or host.startswith("127."):
        return
    if host not in ALLOWED_DOWNLOAD_HOSTS:
        raise ValueError(f"下载 host 不在白名单里：{host}（只允许 {sorted(ALLOWED_DOWNLOAD_HOSTS)}）")


# 安全报告 M-01：允许下载的核心/模型 host 白名单（manifest 里的全部
# url/mirrors + hf-mirror.com 自动替换）。新增来源必须先加进这里。
ALLOWED_DOWNLOAD_HOSTS = frozenset({
    "huggingface.co", "hf-mirror.com",
    "modelscope.cn",
    "cdn.sheetjs.com", "cdn.jsdelivr.net",
})


def _verify_expected_sha256(core_id: str, actual_hex: str, entry: dict[str, Any]) -> None:
    """比对 manifest 里登记的期望 sha256（M-01）。没有登记时不拦（旧
    manifest/历史条目），只记一条警告——拦了会把没哈希的老条目全堵死。"""
    expected = (entry.get("sha256") or "").strip().lower()
    if not expected:
        logger.warning("core %s 的 manifest 里没有登记 sha256，下载内容未做哈希校验", core_id)
        return
    if actual_hex.lower() != expected:
        raise ValueError(
            f"core {core_id} 下载内容 sha256 与 manifest 登记值不符："
            f"实际 {actual_hex[:16]}…，期望 {expected[:16]}…（文件可能被投毒或上游已更新）"
        )


def _candidate_urls(url: str) -> list[str]:
    """Return [url, mirror_url] for Hugging Face links.

    huggingface.co is unreachable (or very slow/flaky) without a proxy from
    inside mainland China, which is where this app's downloads most often
    fail in practice. hf-mirror.com mirrors the exact same repo/file layout,
    so swapping the host is a drop-in fallback — and it works fine outside
    China too, so trying it costs nothing when huggingface.co already works.
    """
    if "huggingface.co" in url:
        mirror = url.replace("huggingface.co", "hf-mirror.com", 1)
        _assert_allowed_download_host(url)
        _assert_allowed_download_host(mirror)
        return [url, mirror]
    _assert_allowed_download_host(url)
    return [url]


def _binary_candidate_urls(entry: dict[str, Any]) -> list[str]:
    """All URLs worth trying for a binary (model weight) download, in order:
    the manifest's own `url`, then any explicit `mirrors` list on the entry
    (e.g. a ModelScope copy — much faster/more reliable than any huggingface.co
    host from inside mainland China), then the automatic hf-mirror.com
    substitution as a last resort. Deduplicated, order preserved.

    安全报告 M-01：每个候选 URL 都要过 host 白名单——manifest 里的 mirrors
    也不例外（白名单之外的 mirror 直接拒绝，不参与下载）。"""
    base = _candidate_urls(entry["url"])  # [url] or [url, hf-mirror substitute]
    primary, *hf_fallback = base
    out: list[str] = [primary, *entry.get("mirrors", []), *hf_fallback]
    seen: set[str] = set()
    deduped: list[str] = []
    for u in out:
        if u not in seen:
            seen.add(u)
            _assert_allowed_download_host(u)
            deduped.append(u)
    return deduped


# Network errors worth retrying against the *same* URL a couple of times
# before giving up on it and moving to the next mirror — a dropped connection
# or a momentary read stall shouldn't throw away a multi-hundred-MB partial
# download and force a full restart.
def _is_retryable(exc: Exception) -> bool:
    import httpx

    if isinstance(exc, (httpx.ConnectTimeout, httpx.ReadTimeout, httpx.WriteTimeout,
                         httpx.ConnectError, httpx.RemoteProtocolError, httpx.PoolTimeout)):
        return True
    if isinstance(exc, httpx.HTTPStatusError):
        return exc.response.status_code in (429, 500, 502, 503, 504)
    return False


def _describe_download_error(exc: Exception) -> str:
    """Turn a raw httpx/network exception into a message that actually tells
    the person what to check, instead of a bare Python exception repr."""
    import httpx

    if isinstance(exc, httpx.ConnectTimeout):
        return "连接超时 — 请检查网络连接，或是否需要配置代理才能访问外网"
    if isinstance(exc, httpx.ReadTimeout):
        return "下载中读取超时 — 网络可能不稳定，可以重试一次"
    if isinstance(exc, httpx.ConnectError):
        return "无法建立连接 — 请检查网络/DNS，或是否需要配置代理（HTTP_PROXY/HTTPS_PROXY 环境变量）才能访问外网"
    if isinstance(exc, httpx.HTTPStatusError):
        return f"服务器返回错误状态码 {exc.response.status_code} — 模型文件地址可能已失效"
    if "CERTIFICATE_VERIFY_FAILED" in str(exc):
        return "SSL 证书校验失败 — 常见于公司网络的中间代理/防火墙拦截了 HTTPS 流量"
    return str(exc)


def _http_client():
    import httpx

    # trust_env=True (default) makes httpx respect HTTP_PROXY/HTTPS_PROXY/NO_PROXY
    # env vars automatically — important on corporate networks that require a
    # proxy for internet access, which plain urllib does NOT do by default.
    kwargs = dict(
        follow_redirects=True,
        timeout=httpx.Timeout(connect=20, read=180, write=30, pool=20),
        headers={"User-Agent": "AIMS-CoreDownloader/1.3"},
    )
    try:
        return httpx.Client(**kwargs)
    except httpx.InvalidURL:
        # httpx cannot parse bracketed IPv6 entries such as "[::1]" in NO_PROXY
        # (it raises InvalidURL "Invalid port: ':1]'" while building the client,
        # before any request is made) — so a machine with a perfectly valid
        # NO_PROXY would fail every core download. Fall back to ignoring the
        # env proxies; direct downloads still work where no proxy is required.
        logger.warning(
            "Proxy env vars could not be parsed by httpx (e.g. bracketed IPv6 "
            "in NO_PROXY); downloading without env proxies."
        )
        return httpx.Client(trust_env=False, **kwargs)


def _stream_one_attempt(url: str, tmp: Path, entry: dict[str, Any], progress_every: int) -> tuple[int, str]:
    """Single GET attempt against one URL, resuming from an existing .part file
    via a Range header when possible. Raises on any failure; caller decides
    whether to retry the same URL, fall through to the next mirror, or give up."""
    import hashlib

    resume_from = tmp.stat().st_size if tmp.is_file() else 0
    headers = {"Range": f"bytes={resume_from}-"} if resume_from else {}

    with _http_client() as client:
        with client.stream("GET", url, headers=headers) as resp:
            if resume_from and resp.status_code == 416:
                # Our partial file is already complete (or the server disagrees
                # about the remote size) — drop it and restart clean.
                resp.close()
                tmp.unlink(missing_ok=True)
                return _stream_one_attempt(url, tmp, entry, progress_every)
            resp.raise_for_status()

            resumed = resume_from and resp.status_code == 206
            sha = hashlib.sha256()
            total = 0
            if resumed:
                # Seed the running hash with what's already on disk so the final
                # sha256 covers the whole file, not just the newly-fetched tail.
                with open(tmp, "rb") as existing:
                    for chunk in iter(lambda: existing.read(1024 * 1024), b""):
                        sha.update(chunk)
                total = resume_from
                logger.info("Resuming %s download from %.0f MB", entry.get("id"), total / 1e6)
            else:
                if resume_from:
                    logger.info("Server ignored Range for %s (got %s) — restarting from scratch",
                                entry.get("id"), resp.status_code)
                tmp.unlink(missing_ok=True)

            last_logged = total
            with open(tmp, "ab" if resumed else "wb") as out:
                for chunk in resp.iter_bytes(1024 * 1024):
                    out.write(chunk)
                    sha.update(chunk)
                    total += len(chunk)
                    if total - last_logged >= progress_every:
                        logger.info("Downloading %s: %.0f MB", entry.get("id"), total / 1e6)
                        last_logged = total
    return total, sha.hexdigest()


def _download_binary_to_disk(
    entry: dict[str, Any], dest: Path, progress_every: int = 50_000_000, attempts_per_url: int = 2,
) -> tuple[int, str]:
    """Stream a large model file (GGUF etc.) straight to disk in chunks — never holds
    the whole thing in memory — and returns (size_bytes, sha256_hex).

    Tries every URL from _binary_candidate_urls() in order (primary host, any
    manifest-declared mirrors such as ModelScope, then the automatic
    hf-mirror.com substitution) so a single blocked/slow host doesn't fail the
    whole download. Within one URL, transient errors (timeouts, connection
    resets, 5xx) are retried a few times with backoff instead of immediately
    giving up — and each retry resumes from the partial file on disk via HTTP
    Range rather than re-downloading bytes already received, so a flaky
    connection doesn't force a multi-GB restart."""
    import time

    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".part")
    candidates = _binary_candidate_urls(entry)

    errors: list[str] = []
    for url in candidates:
        for attempt in range(1, attempts_per_url + 1):
            try:
                total, sha_hex = _stream_one_attempt(url, tmp, entry, progress_every)
                # 安全报告 M-01：下载完立即比对 manifest 登记的期望 sha256。
                # 不符说明这个镜像给的文件被投毒或已不是登记的版本——删掉已
                # 下载的部分文件，换下一个镜像重试，不要把坏文件落盘入库。
                try:
                    _verify_expected_sha256(entry.get("id"), sha_hex, entry)
                except ValueError as e:
                    tmp.unlink(missing_ok=True)
                    errors.append(f"{url} → {e}")
                    logger.warning("Hash mismatch for %s from %s: %s", entry.get("id"), url, e)
                    break  # 这个镜像的内容不对，换下一个镜像
                tmp.replace(dest)
                return total, sha_hex
            except Exception as e:
                errors.append(f"{url} (第{attempt}次) → {_describe_download_error(e)}")
                logger.warning("Download attempt %d/%d failed for %s from %s: %s",
                                attempt, attempts_per_url, entry.get("id"), url, e)
                if attempt < attempts_per_url and _is_retryable(e):
                    time.sleep(min(2 ** attempt, 10))
                    continue
                break  # exhausted retries (or non-retryable) — try the next mirror

    raise RuntimeError("；".join(errors))


def _fetch_core_bytes(entry: dict[str, Any]) -> bytes:
    """Resolve a manifest entry's content, either from the bundled local JSON pack
    or by downloading it from its CDN url (with the same huggingface.co →
    hf-mirror.com fallback as the binary path, for any HF-hosted small files).

    安全报告 M-01：返回内容前比对 manifest 登记的 sha256——本地包被改过
    或 CDN 给了投毒内容都会在这里拦下（本地包不符直接报错，不静默接受）。"""
    import hashlib

    url = entry["url"]
    if url.startswith("local://"):
        rel = url.replace("local://", "", 1)
        rel_path = Path(rel)
        # Try the exact repo-relative path first (source tree), then fall back to
        # searching the same vendor candidate locations used for frozen/EXE builds.
        candidates = [_repo_root() / rel_path, Path.cwd() / rel_path]
        found = next((c for c in candidates if c.is_file()), None)
        if found is None:
            found = find_core_file(rel_path.name)
        if found is None:
            raise FileNotFoundError(f"local core missing: {rel}")
        raw = found.read_bytes()
        _verify_expected_sha256(entry.get("id"), hashlib.sha256(raw).hexdigest(), entry)
        return raw

    errors: list[str] = []
    for candidate_url in _candidate_urls(url):
        try:
            with _http_client() as client:
                resp = client.get(candidate_url)
                resp.raise_for_status()
                raw = resp.content
                try:
                    _verify_expected_sha256(entry.get("id"), hashlib.sha256(raw).hexdigest(), entry)
                except ValueError as e:
                    # 哈希不符：这个源给的内容不对，记下来换下一个镜像；全部
                    # 镜像都不符时下面会把不符原因一起报出来。
                    errors.append(f"{candidate_url} → {e}")
                    logger.warning("Hash mismatch for %s from %s: %s", entry.get("id"), candidate_url, e)
                    continue
                return raw
        except Exception as e:
            errors.append(f"{candidate_url} → {_describe_download_error(e)}")
            logger.warning("Fetch failed for %s from %s: %s", entry.get("id"), candidate_url, e)
            continue
    raise RuntimeError("；".join(errors))


def _entry_kind(entry: dict[str, Any]) -> str:
    if entry.get("kind") in ("llm", "embedding"):
        return entry["kind"]
    return "ai" if str(entry.get("filename", "")).startswith("ai/") else "data"


def list_core_packs_from_db(db) -> list[dict[str, Any]]:
    """Manifest entries merged with whatever has already been downloaded into the DB."""
    from app.models.ai import AICorePack
    from app.services import model_registry

    rows = {row.core_id: row for row in db.query(AICorePack).all()}
    active_llm = model_registry.get_active("llm")
    active_embedding = model_registry.get_active("embedding")

    out: list[dict[str, Any]] = []
    for entry in load_manifest():
        cid = entry.get("id")
        row = rows.get(cid)
        kind = _entry_kind(entry)
        present = bool(row is not None and (
            row.storage != "disk" or (bool(row.file_path) and Path(row.file_path).is_file())
        ))
        out.append(
            {
                "id": cid,
                "name": entry.get("name"),
                "kind": kind,
                "license": entry.get("license"),
                "homepage": entry.get("homepage"),
                "filename": entry.get("filename"),
                "purpose": entry.get("purpose"),
                "in_db": present,
                "size_bytes": row.size_bytes if row else entry.get("size_bytes_hint"),
                "downloaded_at": row.downloaded_at if row else None,
                "engine": entry.get("engine"),
                "params": entry.get("params"),
                "quant": entry.get("quant"),
                "active": (kind == "llm" and cid == active_llm) or (kind == "embedding" and cid == active_embedding),
            }
        )
    return out


def download_core_to_db(db, core_id: str) -> dict[str, Any]:
    """Download (or read the bundled local copy of) one manifest core.

    Small JSON/JS packs are upserted whole into ai_core_packs.content_json/content_text
    (unchanged behaviour). Real binary models (kind: llm/embedding, download_type:
    binary) are streamed straight to disk under settings.MODELS_DIR and only their
    path/size/sha256 are stored in the DB row — this is the piece that makes the
    "AI Model / Core Packs" tab actually download real model weights, not just KB-sized
    config files."""
    from app.models.ai import AICorePack

    entry = get_manifest_entry(core_id)
    if entry is None:
        raise ValueError(f"Unknown core id: {core_id}")

    filename = entry["filename"]
    kind = _entry_kind(entry)
    is_binary = entry.get("download_type") == "binary"

    row = db.query(AICorePack).filter(AICorePack.core_id == core_id).one_or_none()
    if row is None:
        row = AICorePack(core_id=core_id)
        db.add(row)

    row.name = entry.get("name")
    row.kind = kind
    row.license = entry.get("license")
    row.homepage = entry.get("homepage")
    row.filename = filename
    row.purpose = entry.get("purpose")
    row.source_url = entry.get("url")

    if is_binary:
        from app.core.config import settings

        dest = settings.models_dir_path / filename
        size, sha = _download_binary_to_disk(entry, dest)
        row.storage = "disk"
        row.file_path = str(dest)
        row.sha256 = sha
        row.content_json = None
        row.content_text = None
        row.size_bytes = size
    else:
        raw = _fetch_core_bytes(entry)
        content_json = None
        content_text = None
        if filename.endswith(".json"):
            try:
                content_json = json.loads(raw.decode("utf-8"))
            except Exception:
                content_text = raw.decode("utf-8", errors="replace")
        else:
            content_text = raw.decode("utf-8", errors="replace")

        row.storage = "db"
        row.file_path = None
        # 安全报告 M-01：小文件同样把校验过的哈希记进库（以前这里是 None，
        # 导致已下载的小包没有任何可供事后比对的期望值）。
        import hashlib
        row.sha256 = hashlib.sha256(raw).hexdigest()
        row.content_json = content_json
        row.content_text = content_text
        row.size_bytes = len(raw)

        # Best-effort: also drop a copy on disk so the offline/EXE file-based loaders
        # (find_core_file / load_json_core) keep working even if nobody re-runs
        # scripts/download_cores.py.
        try:
            mirror = _repo_root() / "cores" / "vendor" / filename
            mirror.parent.mkdir(parents=True, exist_ok=True)
            mirror.write_bytes(raw)
            load_json_core.cache_clear()
        except Exception:
            logger.warning("Could not mirror %s to cores/vendor/ on disk", filename)

    row.downloaded_at = datetime.now(timezone.utc)
    db.commit()
    db.refresh(row)

    return {
        "id": core_id,
        "name": row.name,
        "kind": row.kind,
        "license": row.license,
        "homepage": row.homepage,
        "filename": row.filename,
        "purpose": row.purpose,
        "in_db": True,
        "size_bytes": row.size_bytes,
        "downloaded_at": row.downloaded_at,
        "engine": entry.get("engine"),
        "params": entry.get("params"),
        "quant": entry.get("quant"),
    }


def get_model_path(db, core_id: str) -> Optional[Path]:
    """Resolve the on-disk path of a downloaded binary model (LLM / embedding)."""
    from app.models.ai import AICorePack

    row = db.query(AICorePack).filter(AICorePack.core_id == core_id).one_or_none()
    if row and row.file_path and Path(row.file_path).is_file():
        return Path(row.file_path)
    # fall back to the predictable manifest-derived path, in case the DB row
    # went missing but the file is still on disk (e.g. DB was reset)
    entry = get_manifest_entry(core_id)
    if entry and entry.get("download_type") == "binary":
        from app.core.config import settings

        cand = settings.models_dir_path / entry["filename"]
        if cand.is_file():
            return cand
    return None


def get_core_pack_content(db, core_id: str) -> Optional[dict[str, Any]]:
    from app.models.ai import AICorePack

    row = db.query(AICorePack).filter(AICorePack.core_id == core_id).one_or_none()
    if row is None:
        return None
    return {
        "id": row.core_id,
        "filename": row.filename,
        "kind": row.kind,
        "content_json": row.content_json,
        "content_text": row.content_text,
    }


def list_ai_cores() -> list[dict[str, Any]]:
    found = []
    for name in (
        "diagnosis_rules.json",
        "health_weights.json",
        "rag_prompts.json",
        "prediction_baseline.json",
    ):
        path = find_core_file("ai", name) or find_core_file(name)
        found.append({
            "id": name,
            "available": path is not None,
            "path": str(path) if path else None,
        })
    return found


# ---------------------------------------------------------------------------
# 模型生命周期：卸载 / 删除（AIMS 1.0 阶段 3-5 补齐，总方案第七部分 7.3）
#
# 卸载（unload）：释放 llama.cpp 在 RAM/VRAM 中的句柄，模型文件保留。
# 删除（delete）：先卸载，再把模型文件从磁盘移除并把数据库行复位为"未下载"。
#   - 仅 llm / embedding 二进制模型可删除（JSON 规则包与业务功能绑定，不可删）；
#   - 激活中的默认模型禁止删除（须先切换到其它模型）；
#   - 路径受控：只允许删除 models_dir 内的文件（防止 DB 记录被篡改后误删任意文件）。
# ---------------------------------------------------------------------------

class ModelDeleteError(Exception):
    """模型删除被拒绝（携带面向用户的中文原因）。"""


def unload_model(db, core_id: str) -> dict[str, Any]:
    from app.services import llm_local, model_registry

    entry = get_manifest_entry(core_id)
    if entry is None:
        raise ValueError(f"Unknown core id: {core_id}")
    kind = _entry_kind(entry)
    if kind not in ("llm", "embedding"):
        raise ModelDeleteError("该模型不是本地推理模型（llm/embedding），无需卸载")
    llm_local.unload(kind)
    return {
        "id": core_id,
        "kind": kind,
        "unloaded": True,
        "active": model_registry.get_active(kind),
        "status": llm_local.status(db),
    }


def delete_model(db, core_id: str) -> dict[str, Any]:
    import shutil

    from app.models.ai import AICorePack
    from app.core.config import settings
    from app.services import llm_local, model_registry

    entry = get_manifest_entry(core_id)
    if entry is None:
        raise ValueError(f"Unknown core id: {core_id}")
    kind = _entry_kind(entry)
    if kind not in ("llm", "embedding"):
        raise ModelDeleteError(
            "内置规则包/知识包与业务功能绑定，不允许通过模型管理删除"
        )
    if model_registry.get_active(kind) == core_id:
        raise ModelDeleteError(
            f"该模型是当前激活的 {kind} 模型，请先切换到其它模型后再删除"
        )

    row = db.query(AICorePack).filter(AICorePack.core_id == core_id).one_or_none()
    file_path: Optional[Path] = None
    if row is not None and row.file_path:
        file_path = Path(row.file_path)
    elif entry.get("download_type") == "binary":
        cand = settings.models_dir_path / entry["filename"]
        if cand.is_file():
            file_path = cand

    deleted_bytes = 0
    if file_path is not None and file_path.is_file():
        # 路径受控：文件必须在 models_dir 内，且必须是模型文件后缀
        models_root = settings.models_dir_path.resolve()
        try:
            inside = file_path.resolve().is_relative_to(models_root)
        except AttributeError:  # Python <3.9 兜底
            inside = str(file_path.resolve()).startswith(str(models_root))
        if not inside:
            raise ModelDeleteError(
                f"模型文件不在模型目录内（{file_path}），拒绝删除以保护任意文件安全"
            )
        if file_path.suffix.lower() not in (".gguf", ".bin", ".onnx"):
            raise ModelDeleteError(
                f"非模型文件类型（{file_path.suffix}），拒绝删除"
            )
        deleted_bytes = file_path.stat().st_size
        # 先释放推理句柄，再删文件
        llm_local.unload(kind)
        file_path.unlink()

    if row is not None:
        row.file_path = None
        row.sha256 = None
        row.size_bytes = None
        row.storage = "db" if row.content_json is not None or row.content_text is not None else row.storage
        db.commit()

    return {
        "id": core_id,
        "kind": kind,
        "deleted": True,
        "freed_bytes": deleted_bytes,
        "file_removed": bool(file_path and deleted_bytes),
        "status": llm_local.status(db),
    }


def scan_local_models(db) -> dict[str, Any]:
    """扫描模型目录中"存在但未登记"的 GGUF 模型并登记入库（总方案 7.2 模型导入）。

    场景：用户离线拿到一个 GGUF 文件，手工放进模型目录（桌面部署的常规操作）。
    扫描按 GGUF 魔数做基本校验、计算 SHA-256 并登记来源 source="local-import"，
    使模型出现在 AI 中心列表里、可被激活/卸载/删除。已登记（在 manifest 或 DB 中
    有对应 filename）的文件跳过。路径受控：只扫描 settings.models_dir_path。
    """
    import hashlib

    from app.models.ai import AICorePack
    from app.core.config import settings

    root = settings.models_dir_path
    known_files = {e.get("filename") for e in load_manifest()}
    known_files |= {row.filename for row in db.query(AICorePack).all() if row.filename}

    registered: list[dict[str, Any]] = []
    skipped: list[str] = []
    for f in sorted(root.rglob("*.gguf")):
        rel = f.relative_to(root).as_posix()
        if rel in known_files or f.name in known_files:
            skipped.append(rel)
            continue
        with open(f, "rb") as fh:
            magic = fh.read(4)
        if magic != b"GGUF":
            skipped.append(rel + " (非GGUF)")
            continue
        size = f.stat().st_size
        h = hashlib.sha256()
        with open(f, "rb") as fh:
            for chunk in iter(lambda: fh.read(1024 * 1024), b""):
                h.update(chunk)
        core_id = f"local-{f.stem}"[:100]
        row = db.query(AICorePack).filter(AICorePack.core_id == core_id).one_or_none()
        if row is None:
            row = AICorePack(core_id=core_id, name=f.stem, kind="ai", license=None,
                             filename=rel, purpose="本地导入的模型文件",
                             source_url="local-import", storage="disk",
                             file_path=str(f), sha256=h.hexdigest(),
                             size_bytes=size)
            db.add(row)
        db.commit()
        registered.append({"id": core_id, "filename": rel, "size_bytes": size,
                           "sha256": h.hexdigest()})
    return {"scanned_dir": str(root), "registered": registered, "skipped": skipped}
