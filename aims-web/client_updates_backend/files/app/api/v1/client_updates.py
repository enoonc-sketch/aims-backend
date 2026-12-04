"""客户端（Tauri）自动更新：AIMS 服务器自己托管客户端更新包。

现场一般不能上外网，所以客户端优先从“它连着的那台 AIMS 服务器”取更新，GitHub Release 只是可选的备用源。
目录（数据目录下，升级 / 卸载都保留）：

    <data_dir>/client_updates/
        latest.json                       Tauri 静态更新清单（tauri-action / publish 脚本生成）
        AIMS_1.2.1_x64-setup.exe          更新包本体（Windows NSIS / macOS .app.tar.gz / Linux AppImage）
        AIMS_1.2.1_x64-setup.exe.sig      签名（内容已写进 latest.json，这里留档）
        AIMS_1.2.1.apk                    安卓安装包（安卓不走 Tauri updater，前端提示下载安装）

接口：
    GET  /api/v1/client/update/{target}/{arch}/{current_version}   Tauri updater 端点：有新版 200 + 清单，没有 204
    GET  /api/v1/client/files/{name}                               下载更新包（登录用户；更新包本身另有 Tauri 签名校验）
    GET  /api/v1/client/latest                                     当前发布的版本信息（前端“关于”页、安卓提示用）
    POST /api/v1/client/publish                                    超管上传 latest.json + 包文件（也可以直接拷到目录里）

安全：
  - 更新包由 Tauri 公钥验签（tauri.conf.json 的 plugins.updater.pubkey），服务器被篡改也装不上；
  - 文件名只允许清单里登记过的，防目录穿越；
  - 上传仅超管，记审计。
"""
from __future__ import annotations

import json
import re
from pathlib import Path
from typing import Any, Optional

from fastapi import APIRouter, Depends, File, Form, HTTPException, Request, UploadFile
from fastapi.responses import FileResponse, JSONResponse, Response

from app.api.deps import get_current_superuser, get_current_user, get_db
from app.models.system import User

router = APIRouter(prefix="/client", tags=["Client updates"])

_SEMVER = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)(?:[-+].*)?$")
_SAFE_NAME = re.compile(r"^[A-Za-z0-9._-]{1,200}$")
_ALLOWED_EXT = (".exe", ".msi", ".zip", ".tar.gz", ".AppImage", ".apk", ".sig", ".dmg", ".deb", ".rpm")
MAX_PACKAGE_BYTES = 600 * 1024 * 1024


def updates_dir() -> Path:
    from app.deploy.paths import load_layout

    d = load_layout().data_dir / "client_updates"
    d.mkdir(parents=True, exist_ok=True)
    return d


def _ver(v: str) -> tuple[int, int, int]:
    m = _SEMVER.match(v.strip())
    if not m:
        raise ValueError(f"not a semver: {v!r}")
    return int(m.group(1)), int(m.group(2)), int(m.group(3))


def load_manifest() -> Optional[dict[str, Any]]:
    p = updates_dir() / "latest.json"
    if not p.is_file():
        return None
    try:
        data = json.loads(p.read_text(encoding="utf-8"))
        _ver(str(data["version"]))
        return data
    except Exception:  # noqa: BLE001 — 坏清单当作没有更新，而不是让客户端报错
        return None


def _local_name(url: str) -> str:
    """清单里的 url 可能是 GitHub 地址或相对文件名；本服务器只认文件名部分。"""
    return url.rstrip("/").rsplit("/", 1)[-1]


@router.get("/update/{target}/{arch}/{current_version}")
def tauri_update(target: str, arch: str, current_version: str, request: Request,
                 _: User = Depends(get_current_user)):
    """Tauri updater 动态端点。target: windows / darwin / linux；arch: x86_64 / aarch64 / i686 / armv7。"""
    m = load_manifest()
    if m is None:
        return Response(status_code=204)
    try:
        if _ver(str(m["version"])) <= _ver(current_version):
            return Response(status_code=204)
    except ValueError:
        return Response(status_code=204)
    plats = m.get("platforms") or {}
    # macOS universal 包同时登记成 darwin-universal；按具体架构找不到时回退
    plat = plats.get(f"{target}-{arch}") or (plats.get("darwin-universal") if target == "darwin" else None)
    if not plat or not plat.get("signature") or not plat.get("url"):
        return Response(status_code=204)
    name = _local_name(plat["url"])
    if (updates_dir() / name).is_file():
        url = str(request.url_for("client_file", name=name))   # 优先走本服务器（内网、离线可用）
    else:
        url = plat["url"]                                       # 本机没放包：用清单原地址（需外网）
    return JSONResponse({
        "version": str(m["version"]).lstrip("v"),
        "notes": m.get("notes") or "",
        "pub_date": m.get("pub_date"),
        "url": url,
        "signature": plat["signature"],
    })


@router.get("/files/{name}", name="client_file")
def client_file(name: str, _: User = Depends(get_current_user)):
    if not _SAFE_NAME.match(name) or not name.endswith(_ALLOWED_EXT):
        raise HTTPException(status_code=404, detail="not found")
    p = updates_dir() / name
    if not p.is_file():
        raise HTTPException(status_code=404, detail="not found")
    return FileResponse(p, filename=name, media_type="application/octet-stream")


@router.get("/latest")
def latest(_: User = Depends(get_current_user)) -> dict[str, Any]:
    """前端用：服务器上发布的客户端版本、更新说明、安卓 APK 文件名（如有）。"""
    m = load_manifest()
    if m is None:
        return {"available": False}
    apk = m.get("android") or {}
    apk_name = _local_name(apk["url"]) if apk.get("url") else None
    return {
        "available": True,
        "version": str(m["version"]).lstrip("v"),
        "notes": m.get("notes") or "",
        "pub_date": m.get("pub_date"),
        "platforms": sorted((m.get("platforms") or {}).keys()),
        "android_apk": apk_name if apk_name and (updates_dir() / apk_name).is_file() else None,
    }


@router.post("/publish")
async def publish(request: Request,
                  manifest: UploadFile = File(..., description="latest.json（Tauri 静态更新清单）"),
                  files: list[UploadFile] = File(default=[], description="清单里引用的更新包 / APK"),
                  db=Depends(get_db),
                  actor: User = Depends(get_current_superuser)):
    """发布客户端新版本：先校验清单，再落盘包文件，最后原子替换 latest.json。"""
    from app.services.audit import record_audit

    raw = await manifest.read(1024 * 1024 + 1)
    if len(raw) > 1024 * 1024:
        raise HTTPException(status_code=413, detail="latest.json too large")
    try:
        m = json.loads(raw.decode("utf-8"))
        _ver(str(m["version"]))
        plats = m.get("platforms") or {}
        if not isinstance(plats, dict) or not plats:
            raise ValueError("platforms is empty")
        for k, v in plats.items():
            if not re.match(r"^(windows|darwin|linux)-(x86_64|aarch64|i686|armv7|universal)$", k):
                raise ValueError(f"bad platform key {k}")
            if not v.get("signature") or not v.get("url"):
                raise ValueError(f"{k}: url / signature required")
    except (ValueError, KeyError, TypeError, UnicodeDecodeError) as e:
        raise HTTPException(status_code=422, detail=f"invalid latest.json: {e}")

    referenced = {_local_name(v["url"]) for v in plats.values()}
    if (m.get("android") or {}).get("url"):
        referenced.add(_local_name(m["android"]["url"]))
    d = updates_dir()
    saved = []
    for f in files:
        name = Path(f.filename or "").name
        if not _SAFE_NAME.match(name) or not name.endswith(_ALLOWED_EXT):
            raise HTTPException(status_code=400, detail=f"bad file name: {name}")
        if name not in referenced and not name.endswith(".sig"):
            raise HTTPException(status_code=400, detail=f"{name} is not referenced by latest.json")
        tmp = d / (name + ".part")
        size = 0
        with tmp.open("wb") as out:
            while chunk := await f.read(1024 * 1024):
                size += len(chunk)
                if size > MAX_PACKAGE_BYTES:
                    out.close()
                    tmp.unlink(missing_ok=True)
                    raise HTTPException(status_code=413, detail=f"{name} too large")
                out.write(chunk)
        tmp.replace(d / name)
        saved.append({"name": name, "size": size})

    tmp = d / "latest.json.part"
    tmp.write_text(json.dumps(m, ensure_ascii=False, indent=2), encoding="utf-8")
    tmp.replace(d / "latest.json")
    record_audit(db, user_id=actor.id, action="CLIENT_UPDATE_PUBLISH", entity="client", entity_id=str(m["version"])[:50],
                 detail={"files": saved, "platforms": sorted(plats)},
                 ip_address=request.client.host if request.client else None)
    db.commit()
    missing = sorted(n for n in referenced if not (d / n).is_file())
    return {"ok": True, "version": str(m["version"]).lstrip("v"), "saved": saved, "missing_locally": missing}
