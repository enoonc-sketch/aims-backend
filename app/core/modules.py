"""可选功能模块开关。

默认(DISABLED_MODULES 为空)什么都不变。要瘦身时在环境变量/aims.env 里写：
    DISABLED_MODULES=ai,templates,lab,external
被关闭的模块：后端不挂载其接口（调用返回 404），前端侧栏隐藏对应入口。数据表和代码仍在，随时可以重新打开。
"""
from __future__ import annotations

import logging

logger = logging.getLogger("aims")

# 模块名 -> 前端页面 id（showPage 的参数）
MODULES: dict[str, tuple[str, ...]] = {
    "ai": ("ai", "know"),       # AI 诊断、AI 工作室、知识库
    "templates": ("tpl",),      # 模板中心
    "lab": ("lab",),            # 实验室
    "external": ("ext",),       # 外部数据源（管理员）
}


def disabled() -> set[str]:
    from app.core import config

    raw = str(getattr(config.settings, "DISABLED_MODULES", "") or "")
    names = {x.strip().lower() for x in raw.split(",") if x.strip()}
    unknown = names - set(MODULES)
    if unknown:
        logger.warning("DISABLED_MODULES 里有不认识的模块 %s（可用：%s）", sorted(unknown), ", ".join(MODULES))
    return names & set(MODULES)


def is_enabled(name: str) -> bool:
    return name not in disabled()


def hidden_pages() -> list[str]:
    return sorted(p for m in disabled() for p in MODULES[m])
