"""客户端自动更新接口：/api/v1/client/*"""
import io
import json

import pytest


@pytest.fixture()
def upd_dir(tmp_path, monkeypatch):
    from app.api.v1 import client_updates as cu
    d = tmp_path / "client_updates"
    d.mkdir()
    monkeypatch.setattr(cu, "updates_dir", lambda: d)
    return d


def _manifest(version="1.3.0", **plats):
    return {
        "version": version, "notes": "修复若干问题", "pub_date": "2026-11-22T00:00:00Z",
        "platforms": plats or {"windows-x86_64": {"signature": "SIG", "url": "https://github.com/x/y/releases/download/v1.3.0/AIMS_1.3.0_x64-setup.exe"}},
    }


def test_no_manifest_returns_204(client, upd_dir):
    assert client.get("/api/v1/client/update/windows/x86_64/1.2.0").status_code == 204


def test_newer_version_served_from_local_file_when_present(client, upd_dir):
    (upd_dir / "latest.json").write_text(json.dumps(_manifest()), encoding="utf-8")
    r = client.get("/api/v1/client/update/windows/x86_64/1.2.0")
    assert r.status_code == 200 and r.json()["version"] == "1.3.0" and r.json()["signature"] == "SIG"
    assert r.json()["url"].startswith("https://github.com/")      # 本机没放包：用清单原地址
    (upd_dir / "AIMS_1.3.0_x64-setup.exe").write_bytes(b"x")
    r = client.get("/api/v1/client/update/windows/x86_64/1.2.0")
    assert "/api/v1/client/files/AIMS_1.3.0_x64-setup.exe" in r.json()["url"]   # 放了包：走本服务器


@pytest.mark.parametrize("current", ["1.3.0", "1.4.0", "v1.3.0"])
def test_same_or_older_returns_204(client, upd_dir, current):
    (upd_dir / "latest.json").write_text(json.dumps(_manifest()), encoding="utf-8")
    assert client.get(f"/api/v1/client/update/windows/x86_64/{current}").status_code == 204


def test_unknown_platform_returns_204_and_darwin_falls_back_to_universal(client, upd_dir):
    m = _manifest(**{"darwin-universal": {"signature": "S", "url": "AIMS.app.tar.gz"}})
    (upd_dir / "latest.json").write_text(json.dumps(m), encoding="utf-8")
    assert client.get("/api/v1/client/update/linux/x86_64/1.0.0").status_code == 204
    assert client.get("/api/v1/client/update/darwin/aarch64/1.0.0").json()["signature"] == "S"


def test_requires_login(anon_client, upd_dir):
    assert anon_client.get("/api/v1/client/update/windows/x86_64/1.0.0").status_code == 401
    assert anon_client.get("/api/v1/client/latest").status_code == 401


@pytest.mark.parametrize("name", ["../secret.txt", "a/b.exe", "x.py", "latest.json"])
def test_file_download_rejects_unsafe_names(client, upd_dir, name):
    assert client.get(f"/api/v1/client/files/{name}").status_code == 404


def test_publish_validates_and_writes_atomically(client, upd_dir):
    m = _manifest(**{"windows-x86_64": {"signature": "SIG", "url": "AIMS_1.3.0_x64-setup.exe"}})
    files = [("manifest", ("latest.json", io.BytesIO(json.dumps(m).encode()), "application/json")),
             ("files", ("AIMS_1.3.0_x64-setup.exe", io.BytesIO(b"bin"), "application/octet-stream"))]
    r = client.post("/api/v1/client/publish", files=files)
    assert r.status_code == 200, r.text
    assert r.json()["missing_locally"] == []
    assert json.loads((upd_dir / "latest.json").read_text(encoding="utf-8"))["version"] == "1.3.0"
    assert client.get("/api/v1/client/latest").json()["version"] == "1.3.0"


@pytest.mark.parametrize("bad", [{"version": "abc", "platforms": {}}, {"version": "1.0.0", "platforms": {"evil-x": {"url": "a", "signature": "b"}}},
                                 {"version": "1.0.0", "platforms": {"windows-x86_64": {"url": "a"}}}])
def test_publish_rejects_bad_manifest(client, upd_dir, bad):
    r = client.post("/api/v1/client/publish", files=[("manifest", ("latest.json", io.BytesIO(json.dumps(bad).encode()), "application/json"))])
    assert r.status_code == 422


def test_publish_rejects_unreferenced_file(client, upd_dir):
    m = _manifest(**{"windows-x86_64": {"signature": "SIG", "url": "A.exe"}})
    r = client.post("/api/v1/client/publish", files=[
        ("manifest", ("latest.json", io.BytesIO(json.dumps(m).encode()), "application/json")),
        ("files", ("other.exe", io.BytesIO(b"x"), "application/octet-stream"))])
    assert r.status_code == 400
