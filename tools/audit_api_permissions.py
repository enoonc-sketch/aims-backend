"""全量 API 路由权限静态审计（阶段 A）。

遍历 FastAPI 应用注册的全部 APIRoute，递归解析每条路由的依赖链，输出：
  - 是否有登录依赖（get_current_user / get_current_superuser / require_permission 的 dependency）
  - 权限码（require_permission 返回的 dependency 上的 _permission_code 属性）
  - 是否仅超级管理员（get_current_superuser）
  - 风险等级：
      PUBLIC_OK               白名单公开端点
      CRITICAL_NO_AUTH        无登录依赖且不在白名单
      HIGH_WRITE_WITHOUT_RBAC 写接口（POST/PUT/PATCH/DELETE）只有登录、没有权限码、也不是仅超管
      MEDIUM_READ_ONLY_LOGIN  读接口只有登录、没有权限码
      PASS                    已挂权限码，或仅超级管理员（超管门严于任何权限码）

报告写到 docs/api_permission_audit_report.json，并打印统计。
运行：python tools/audit_api_permissions.py
"""
from __future__ import annotations

import json
import os
import secrets
import sys
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT_DIR))

# 审计只静态遍历路由，不需要真实数据库；给 settings 注入一次性密钥避免导入期报错。
os.environ.setdefault("SECRET_KEY", secrets.token_urlsafe(48))
os.environ.setdefault("AUTO_INIT_DB", "false")

from fastapi.routing import APIRoute  # noqa: E402

from app.main import app  # noqa: E402

# 允许无登录依赖访问的真实路径白名单。
PUBLIC_ALLOWLIST = {
    ("POST", "/api/v1/auth/login"),
    ("POST", "/api/v1/auth/refresh"),
    ("POST", "/api/v1/communication/ingest"),  # H-03 网关密钥鉴权，不走用户登录
    ("POST", "/api/v1/auth/ui-state"),         # 托盘登录状态上报（可选鉴权）
    ("GET", "/health"),
    ("GET", "/ui"),
    ("GET", "/docs"),
    ("GET", "/openapi.json"),
    ("GET", "/redoc"),
}

WRITE_METHODS = {"POST", "PUT", "PATCH", "DELETE"}

_RISK_ORDER = {
    "CRITICAL_NO_AUTH": 0,
    "HIGH_WRITE_WITHOUT_RBAC": 1,
    "MEDIUM_READ_ONLY_LOGIN": 2,
    "PASS": 3,
    "PUBLIC_OK": 4,
}


def inspect_dependencies(route: APIRoute) -> dict:
    """递归解析路由依赖链，提取登录依赖、超管依赖与权限码。"""
    dep_names: list[str] = []
    permission_codes: list[str] = []
    has_auth = False
    superuser_only = False

    def _walk(dependant) -> None:
        nonlocal has_auth, superuser_only
        if dependant is None:
            return
        call = getattr(dependant, "call", None)
        if call is not None:
            name = getattr(call, "__name__", str(call))
            dep_names.append(name)
            code = getattr(call, "_permission_code", None)
            if code:
                permission_codes.append(code)
                has_auth = True
            elif name == "get_current_superuser":
                superuser_only = True
                has_auth = True
            elif name in ("get_current_user", "get_current_user_optional"):
                # get_current_user_optional 单独出现不算登录门（可选鉴权）；
                # 它作为 get_current_user 的子依赖出现时由父级命名命中。
                if name == "get_current_user":
                    has_auth = True
        for sub in getattr(dependant, "dependencies", []) or []:
            _walk(sub)

    _walk(route.dependant)
    return {
        "has_auth": has_auth,
        "superuser_only": superuser_only,
        "permission_codes": sorted(set(permission_codes)),
        "raw_dependencies": sorted(set(dep_names)),
    }


def classify(method: str, path: str, dep_info: dict) -> str:
    if (method, path) in PUBLIC_ALLOWLIST:
        return "PUBLIC_OK"
    if not dep_info["has_auth"]:
        return "CRITICAL_NO_AUTH"
    if dep_info["permission_codes"] or dep_info["superuser_only"]:
        return "PASS"
    if method in WRITE_METHODS:
        return "HIGH_WRITE_WITHOUT_RBAC"
    return "MEDIUM_READ_ONLY_LOGIN"


def run_audit() -> dict:
    report = []
    for route in app.routes:
        if not isinstance(route, APIRoute):
            continue
        dep_info = inspect_dependencies(route)
        for method in sorted(route.methods or []):
            report.append({
                "method": method,
                "path": route.path,
                "endpoint": f"{route.endpoint.__module__}.{route.endpoint.__name__}",
                "has_auth": dep_info["has_auth"],
                "superuser_only": dep_info["superuser_only"],
                "permission_codes": dep_info["permission_codes"],
                "risk_level": classify(method, route.path, dep_info),
                "dependencies": dep_info["raw_dependencies"],
            })
    report.sort(key=lambda x: (_RISK_ORDER[x["risk_level"]], x["path"], x["method"]))

    out_file = ROOT_DIR / "docs" / "api_permission_audit_report.json"
    out_file.parent.mkdir(parents=True, exist_ok=True)
    out_file.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")

    counts: dict[str, int] = {}
    for item in report:
        counts[item["risk_level"]] = counts.get(item["risk_level"], 0) + 1
    write_total = sum(1 for i in report if i["method"] in WRITE_METHODS)
    write_with_code = sum(1 for i in report if i["method"] in WRITE_METHODS and i["permission_codes"])
    print(f"扫描完成，共 {len(report)} 个端点（写接口 {write_total} 个，其中带权限码 {write_with_code} 个）。")
    for level in ("CRITICAL_NO_AUTH", "HIGH_WRITE_WITHOUT_RBAC", "MEDIUM_READ_ONLY_LOGIN", "PASS", "PUBLIC_OK"):
        print(f"  {level}: {counts.get(level, 0)}")
    print(f"详细报告已生成至: {out_file}")
    return {"counts": counts, "report": report}


if __name__ == "__main__":
    run_audit()
