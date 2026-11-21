"""外部抓取逐请求 SSRF 拦截（补丁 1.0.14-p1）。不需要真浏览器：用假 route/request。"""
from app.services import external_scraper


class _Req:
    def __init__(self, url):
        self.url = url


class _Route:
    def __init__(self):
        self.result = None

    def continue_(self):
        self.result = "continue"

    def abort(self, reason=None):
        self.result = f"abort:{reason}"


def _run(handler, url):
    r = _Route()
    handler(r, _Req(url))
    return r.result


def test_blocks_loopback_private_metadata():
    h = external_scraper._make_request_guard()
    for url in ("http://127.0.0.1/admin", "http://10.0.0.5/", "http://192.168.1.1/",
                "http://169.254.169.254/latest/meta-data/", "http://[::1]/", "file:///etc/passwd"):
        assert _run(h, url).startswith("abort"), url


def test_allows_inline_schemes():
    h = external_scraper._make_request_guard()
    assert _run(h, "data:text/plain,hi") == "continue"
    assert _run(h, "about:blank") == "continue"


def test_allows_public_ip(monkeypatch):
    import ipaddress
    from app.services import ssrf_guard
    monkeypatch.setattr(ssrf_guard, "resolve_host", lambda h: [ipaddress.ip_address("93.184.216.34")])
    h = external_scraper._make_request_guard()
    assert _run(h, "https://vendor.example.com/login") == "continue"


def test_verdict_cached_per_host(monkeypatch):
    import ipaddress
    from app.services import ssrf_guard
    calls = []
    def fake(h):
        calls.append(h)
        return [ipaddress.ip_address("93.184.216.34")]
    monkeypatch.setattr(ssrf_guard, "resolve_host", fake)
    h = external_scraper._make_request_guard()
    for p in ("/a.js", "/b.css", "/c.png"):
        _run(h, "https://vendor.example.com" + p)
    assert len(calls) == 1
