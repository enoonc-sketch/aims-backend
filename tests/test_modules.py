"""模块开关：默认全开；关闭后接口不挂载、页面入口被列出。"""
import importlib

import pytest

from app.core import config, modules


def _paths():
    import app.api.v1.router as r
    importlib.reload(r)
    from fastapi import FastAPI
    a = FastAPI()
    a.include_router(r.api_router)
    return set(a.openapi()["paths"])  # 新版 FastAPI 的 router.routes 是惰性对象，用 openapi 取真实路径


@pytest.fixture(autouse=True)
def _restore():
    old = config.settings.DISABLED_MODULES
    yield
    config.settings.DISABLED_MODULES = old
    import app.api.v1.router as r
    importlib.reload(r)


def test_default_everything_enabled():
    config.settings.DISABLED_MODULES = ""
    assert modules.disabled() == set() and modules.hidden_pages() == []
    p = _paths()
    assert any(x.startswith("/ai") for x in p) and any(x.startswith("/templates") for x in p)
    assert any(x.startswith("/external") for x in p)


def test_disable_ai_and_templates():
    config.settings.DISABLED_MODULES = "ai, Templates ,nonsense"
    assert modules.disabled() == {"ai", "templates"}
    assert modules.hidden_pages() == ["ai", "know", "tpl"]
    p = _paths()
    assert not any(x.startswith("/ai") or x.startswith("/knowledge") or x.startswith("/templates") for x in p)
    assert any(x.startswith("/devices") for x in p) and any(x.startswith("/alarms") for x in p)  # 核心不受影响
