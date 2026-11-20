"""自检客户端 TLS 校验范围（安全报告 L-01）：只对回环地址跳过证书校验。"""
import ssl
import urllib.request

from app.deploy.selftest import Client, _is_loopback_url


def _https_context(client):
    for h in client.opener.handlers:
        if isinstance(h, urllib.request.HTTPSHandler):
            return h._context
    raise AssertionError("no HTTPSHandler in opener")


def test_loopback_detection():
    assert _is_loopback_url("http://127.0.0.1:8000")
    assert _is_loopback_url("https://localhost:8443/x")
    assert _is_loopback_url("https://[::1]:8443/")
    assert _is_loopback_url("http://127.0.0.2:8000")
    assert not _is_loopback_url("https://192.168.10.101:8443/")
    assert not _is_loopback_url("https://aims.example.com/")
    assert not _is_loopback_url("https://example.com.evil.com/")


def test_loopback_client_skips_verification():
    ctx = _https_context(Client("https://127.0.0.1:8443"))
    assert ctx.verify_mode == ssl.CERT_NONE
    assert ctx.check_hostname is False


def test_non_loopback_client_verifies():
    ctx = _https_context(Client("https://192.168.10.101:8443"))
    assert ctx.verify_mode == ssl.CERT_REQUIRED
    assert ctx.check_hostname is True
