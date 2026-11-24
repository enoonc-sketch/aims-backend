"""Tests for the shared download-mirror policy (app/services/download_mirrors.py).

Covers: host-based mirror rules (HF / GitHub / jsdelivr / unpkg / SheetJS),
mode ordering (auto / mirror_first / primary_only), manifest-mirror merge,
dedupe, env overrides and labels. No network access — all pure URL logic.
"""
from app.services import download_mirrors as dm


def test_hf_gets_hf_mirror_variant():
    url = "https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/model.gguf"
    variants = dm.mirror_variants(url, dm.MirrorConfig())
    assert variants == [
        "https://hf-mirror.com/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/model.gguf"
    ]


def test_hf_mirror_base_is_configurable():
    cfg = dm.MirrorConfig(hf_mirror_base="https://hf-mirror.example.local")
    url = "https://huggingface.co/org/repo/resolve/main/model.gguf"
    assert dm.mirror_variants(url, cfg) == [
        "https://hf-mirror.example.local/org/repo/resolve/main/model.gguf"
    ]


def test_github_release_gets_ghproxy_variant():
    cfg = dm.MirrorConfig()
    url = "https://github.com/ggml-org/llama.cpp/releases/download/b1234/llama-b1234-bin-win-cpu-x64.zip"
    assert dm.mirror_variants(url, cfg) == [
        "https://ghproxy.cn/https://github.com/ggml-org/llama.cpp/releases/download/b1234/llama-b1234-bin-win-cpu-x64.zip"
    ]
    assert dm.mirror_variants(
        "https://raw.githubusercontent.com/o/r/main/file.txt", cfg) == [
        "https://ghproxy.cn/https://raw.githubusercontent.com/o/r/main/file.txt"
    ]
    assert dm.mirror_variants(
        "https://objects.githubusercontent.com/abc/file.zip", cfg) == [
        "https://ghproxy.cn/https://objects.githubusercontent.com/abc/file.zip"
    ]


def test_ghproxy_base_is_configurable():
    cfg = dm.MirrorConfig(ghproxy_base="https://ghproxy.example.local")
    url = "https://github.com/o/r/releases/download/v1/a.zip"
    assert dm.mirror_variants(url, cfg) == [
        "https://ghproxy.example.local/https://github.com/o/r/releases/download/v1/a.zip"
    ]


def test_jsdelivr_and_unpkg_mirror_each_other():
    cfg = dm.MirrorConfig()
    jsdelivr = "https://cdn.jsdelivr.net/npm/chart.js@4.4.1/dist/chart.umd.min.js"
    assert dm.mirror_variants(jsdelivr, cfg) == [
        "https://unpkg.com/chart.js@4.4.1/dist/chart.umd.min.js"
    ]
    assert dm.mirror_variants(
        "https://unpkg.com/chart.js@4.4.1/dist/chart.umd.min.js", cfg) == [jsdelivr]


def test_sheetjs_cdn_has_no_verified_mirror():
    # xlsx 0.20.3 was never published to npm (jsDelivr/unpkg/bootcdn/
    # staticfile all 404 for it, verified 2026-11-24), so no npm mirror
    # rule is offered for cdn.sheetjs.com — the entry stays primary-only
    # instead of trying known-dead URLs.
    url = "https://cdn.sheetjs.com/xlsx-0.20.3/package/dist/xlsx.full.min.js"
    assert dm.mirror_variants(url, dm.MirrorConfig()) == []
    assert dm.candidate_urls(url, config=dm.MirrorConfig(mode="auto")) == [url]


def test_unknown_host_gets_no_mirror():
    assert dm.mirror_variants("https://example.com/file.bin", dm.MirrorConfig()) == []


def test_mode_auto_primary_first():
    cfg = dm.MirrorConfig(mode="auto")
    url = "https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/m.gguf"
    cands = dm.candidates(url, ["https://modelscope.cn/models/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/master/m.gguf"], cfg)
    assert [c.url for c in cands] == [
        url,
        "https://modelscope.cn/models/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/master/m.gguf",
        "https://hf-mirror.com/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/m.gguf",
    ]
    assert [c.kind for c in cands] == ["primary", "manifest", "mirror"]


def test_mode_mirror_first_is_default_and_puts_mirrors_first():
    cfg = dm.get_config(env={})
    assert cfg.mode == "mirror_first"
    url = "https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/m.gguf"
    cands = dm.candidates(url, ["https://modelscope.cn/models/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/master/m.gguf"], cfg)
    assert [c.url for c in cands] == [
        "https://modelscope.cn/models/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/master/m.gguf",
        "https://hf-mirror.com/Qwen/Qwen2.5-0.5B-Instruct-GGUF/resolve/main/m.gguf",
        url,
    ]


def test_mode_primary_only_tries_nothing_else():
    cfg = dm.MirrorConfig(mode="primary_only")
    url = "https://huggingface.co/o/r/resolve/main/m.gguf"
    assert dm.candidate_urls(url, ["https://modelscope.cn/x"], cfg) == [url]


def test_candidates_dedupe():
    cfg = dm.MirrorConfig(mode="auto")
    url = "https://example.com/model.gguf"
    assert dm.candidate_urls(url, ["https://example.com/model.gguf"], cfg) == [url]


def test_normalize_mode_falls_back_to_default():
    assert dm.normalize_mode("bogus") == "mirror_first"
    assert dm.normalize_mode(None) == "mirror_first"
    assert dm.normalize_mode("AUTO") == "auto"


def test_env_overrides_mode_and_bases(monkeypatch):
    monkeypatch.setenv("AIMS_DOWNLOAD_MIRROR_MODE", "primary_only")
    monkeypatch.setenv("AIMS_DOWNLOAD_GHPROXY", "https://gh.example")
    monkeypatch.setenv("AIMS_DOWNLOAD_HF_MIRROR", "https://hf.example")
    cfg = dm.get_config()
    assert cfg.mode == "primary_only"
    assert cfg.ghproxy_base == "https://gh.example"
    assert cfg.hf_mirror_base == "https://hf.example"


def test_labels_name_the_source():
    assert dm.label_for("https://huggingface.co/o/r/resolve/main/m.gguf") == "huggingface.co 官方源"
    assert dm.label_for("https://hf-mirror.com/o/r/resolve/main/m.gguf") == "hf-mirror.com 镜像"
    assert dm.label_for("https://modelscope.cn/models/o/r/resolve/main/m.gguf") == "ModelScope 镜像"
    assert dm.label_for("https://ghproxy.cn/https://github.com/o/r/releases/download/v1/a.zip") == "ghproxy.cn 镜像"
    assert dm.label_for("https://unpkg.com/x@1.0.0/f.js") == "unpkg 镜像"


def test_describe_reports_current_policy():
    info = dm.describe(dm.MirrorConfig(mode="auto"))
    assert info["mode"] == "auto"
    assert {m["id"] for m in info["modes"]} == {"auto", "mirror_first", "primary_only"}
    assert info["ghproxy_base"] == "https://ghproxy.cn"
    assert any("github.com" in r["host"] for r in info["rules"])
