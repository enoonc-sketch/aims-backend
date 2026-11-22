#!/usr/bin/env python3
"""接口覆盖核对：后端路由 × 新前端调用。

用法（仓库根目录）：
    python aims-web/tools/coverage.py            # 打印汇总，有未说明的缺口时退出码 1
    python aims-web/tools/coverage.py --list     # 列出新前端没调用的接口

"有意不调用"的接口写在 IGNORED 里并注明原因；新增后端接口而前端没接、也没写进 IGNORED，CI 就会失败。
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
API = ROOT / "app" / "api" / "v1"
WEB = ROOT / "aims-web" / "src"

# 方法 路径 -> 原因（与 docs/接口覆盖核对表.md 的 ➖ 一致）
IGNORED: dict[str, str] = {
    "GET /ai/cores-info": "信息已由 /ai/cores 覆盖",
    "GET /analysis/cores-info": "元数据接口",
    "GET /ai/cores/{}/content": "调试用",
    "POST /ai/cores/download-all": "可逐个下载",
    "POST /ai/diagnosis/train": "后台按需训练",
    "GET /ai/engine": "由 /ai/engines + /ai/models 替代",
    "GET /ai/devices/search": "设备选择器本地过滤",
    "GET /ai/devices/{}/context": "未使用",
    "GET /ai/diagnoses/{}": "诊断详情随结果返回",
    "GET /alarms/maintenance-windows": "与 /maintenance/windows 重复",
    "POST /alarms/maintenance-windows": "与 /maintenance/windows 重复",
    "DELETE /alarms/maintenance-windows/{}": "与 /maintenance/windows 重复",
    "POST /alarms": "调试/集成用",
    "GET /auth/ui-state": "仅托盘",
    "POST /auth/ui-state/alarms/ack": "仅托盘",
    "POST /communication/ingest": "网关上报",
    "POST /import-validation/preview": "各导入接口内已校验",
    "GET /maintenance/sop/generate": "由 /ai/sop/generate 替代",
    "GET /measurements": "原始查询（集成用）",
    "POST /measurements": "采集写入",
    "POST /measurements/batch": "采集批量写入",
    "GET /system/metrics": "Prometheus",
    "GET /system/settings/{}": "由 /system/advanced 替代",
    "PUT /system/settings/{}": "由 /system/advanced 替代",
    "GET /external/databases/{}/continuity": "由 /external/gaps 替代",
    "GET /assets/{}/documents": "资产附件，界面待需求",
    "POST /assets/{}/documents": "资产附件，界面待需求",
    "GET /assets/by-device/{}/roi": "由 /assets/{id}/roi 替代",
    "GET /assets/{}": "列表已含全部字段",
    "GET /calibration/{}": "列表已含全部字段",
    "GET /gateways/{}": "列表已含全部字段",
    "GET /knowledge/documents/{}": "列表已含全部字段",
    "GET /maintenance/work-orders/{}": "列表已含全部字段",
    "GET /external/sources/{}": "列表已含全部字段",
    "GET /external/databases/{}": "列表已含全部字段",
    "GET /analysis/datasets/{}": "列表已含全部字段",
    "POST /analysis/datasets": "数据集由导入生成",
    "POST /devices/{}/components": "测点经 TAG 导入维护",
    "POST /maintenance/records": "记录由工单完工生成",
    "GET /client/update/{}/{}/{}": "Tauri 更新端点：由 Rust 侧 src-tauri/src/lib.rs check_update 调用",
    "POST /client/publish": "发布更新包：scripts/publish-update.mjs 调用",
    "GET /client/files/{}": "更新包下载：Tauri updater（Rust）与安卓 openUrl 拼接文件名访问",
}
IGNORED_PREFIX = {"/industrial/": "工业数据模型接口（供集成方）"}


def norm(p: str) -> str:
    p = re.sub(r"\$\{[^}]*\}", "{}", p)
    p = re.sub(r"\{[^}]*\}", "{}", p)
    return p.rstrip("/") or "/"


def backend() -> set[tuple[str, str]]:
    out = set()
    for f in API.glob("*.py"):
        s = f.read_text(encoding="utf-8")
        prefixes = dict(re.findall(r'(\w+)\s*=\s*APIRouter\(\s*prefix="([^"]*)"', s))
        for router, meth, path in re.findall(r'@(\w+)\.(get|post|put|patch|delete)\(\s*"([^"]*)"', s):
            out.add((meth.upper(), norm(prefixes.get(router, "") + path)))
    return out


def used(src: str, path: str) -> bool:
    pat = re.escape(path).replace(re.escape("{}"), r"\$\{[^}]+\}")
    return re.search(r"['`]" + pat + r"/?(?=['`?]|\s*\+|\$\{)", src) is not None


def main() -> int:
    src = "\n".join(p.read_text(encoding="utf-8") for p in WEB.rglob("*") if p.suffix in (".ts", ".vue"))
    rows = sorted(backend(), key=lambda x: (x[1], x[0]))
    covered = [r for r in rows if used(src, r[1])]
    ignored = [r for r in rows if r not in covered and (f"{r[0]} {r[1]}" in IGNORED or any(r[1].startswith(p) for p in IGNORED_PREFIX))]
    missing = [r for r in rows if r not in covered and r not in ignored]
    print(f"后端接口 {len(rows)}：前端已调用 {len(covered)}，有意不调用 {len(ignored)}，缺口 {len(missing)}")
    if "--list" in sys.argv or missing:
        for m, p in missing:
            print(f"  ❌ {m:6} {p}")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
