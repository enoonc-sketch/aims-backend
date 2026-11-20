"""前端：登录门禁、AI 中心标签页与推理引擎页、默认账号提示（静态解析 frontend.html）。

这些都是真实出过的问题：
- AI 中心标签页按位置映射文案，加了“选型”之后整体错位，“LLM 对话”被叫成“模型下载”；
- “安装推理引擎”按钮用裸 fetch、不带令牌，登录了管理员也必定 401；
- doLogout 里局部变量 t 遮住了翻译函数 t()，点“退出登录”会抛 “t is not a function”。
"""

from __future__ import annotations

import re
from pathlib import Path

HTML = (Path(__file__).resolve().parents[1] / "frontend.html").read_text(encoding="utf-8")


def _func(name: str) -> str:
    m = re.search(r"(?:^|\n)(?:async )?function %s\(.*?\n\}\n" % re.escape(name), HTML, re.S)
    assert m, f"找不到函数 {name}"
    return m.group(0)


# ------------------------------------------------------------------ AI 中心
def test_ai_tabs_are_key_driven_and_distinct():
    assert "aiTabs[" not in HTML, "不要再按位置映射 AI 标签页"
    tabs = re.findall(r"""<button class="tab-btn[^"]*" onclick="switchAiTab\('(\w+)',this\)"([^>]*)>""", HTML)
    assert [t for t, _ in tabs] == ["diag", "pred", "health", "sel", "chat", "models"]
    keys = []
    for _, attrs in tabs:
        m = re.search(r'data-ai-i18n="(\w+)"', attrs)
        assert m, "AI 标签页缺 data-ai-i18n"
        keys.append(m.group(1))
    for lang_marker in ("tabSel: 'Selection'", "tabSel: '选型'"):
        i = HTML.index(lang_marker)
        block = HTML[max(0, i - 2500): i + 200]
        vals = [re.search(r"\b%s: (?:'([^']*)'|\"([^\"]*)\")" % k, block) for k in keys]
        assert all(vals), (lang_marker, keys)
        names = [v.group(1) or v.group(2) for v in vals]
        assert len(set(names)) == len(names), f"AI 标签页名称重复：{names}"


def test_chat_tab_is_called_model_application_and_models_tab_has_engine():
    assert "tabApply: '模型应用'" in HTML or 'tabApply: "模型应用"' in HTML
    assert "模型下载 / 本地推理引擎" in HTML and "本地模型推理引擎" in HTML
    assert 'id="aiSecEngine"' in HTML and 'id="pyPackagesList"' in HTML and 'id="aiEngineBanner"' in HTML


def test_engine_install_is_authenticated():
    body = _func("installPyPackage")
    assert "aimsFetch(" in body
    assert "fetch(apiBase()" not in body, "安装接口要求超级管理员令牌，不能用裸 fetch"


# ------------------------------------------------------------------ 脚本健壮性
def test_no_function_shadows_the_translation_function():
    funcs = list(re.finditer(r"(?:^|\n)(?:async )?function (\w+)\(([^)]*)\)\s*\{", HTML))
    bad = []
    for i, m in enumerate(funcs):
        end = funcs[i + 1].start() if i + 1 < len(funcs) else len(HTML)
        seg = HTML[m.start():end]
        shadow = re.search(r"\b(var|let|const)\s+t\s*=", seg) or re.search(r"(^|,)\s*t\s*(,|$)", m.group(2))
        if shadow and re.search(r"""(?<![\w.])t\(\s*['"]""", seg):
            bad.append(m.group(1))
    assert not bad, f"这些函数里局部变量 t 遮住了翻译函数 t()：{bad}"


# ------------------------------------------------------------------ 登录门禁
def test_login_gate_covers_advanced_pages():
    m = re.search(r"var AIMS_LOCKED_PAGES = \[([^\]]*)\]", HTML)
    assert m
    locked = set(re.findall(r"'(\w+)'", m.group(1)))
    # 除仪表盘（落地页）外，侧栏所有页面未登录都不能打开
    assert locked == {"dev", "comm", "alarm", "data", "danal", "ai", "know", "tpl", "maint", "asset", "lab", "ext", "sys"}
    assert "dash" not in locked
    show = _func("showPage")
    assert show.index("aimsPageLocked(id)") < show.index("classList.remove('active')"), "门禁必须在切页之前"
    assert "aimsAfterLogin();" in _func("doLogin")          # 登录后回到原来想去的页面
    assert "aimsKickIfLocked();" in _func("aimsSessionExpired")   # 退出/失效后踢回登录页
    assert ".nav-btn.locked::after" in HTML


def test_default_account_hint_and_prefill():
    assert 'id="loginUser" value="admin"' in HTML
    assert 'data-i18n="loginDefaultHint"' in HTML
    assert "默认账号 / 密码：admin / admin" in HTML
    for needle in ("admin123", "op123", "maint123", "sys123"):     # 旧的演示口令仍不得出现在前端
        assert needle not in HTML


# ------------------------------------------------------------------ 数据分析页
def test_data_analysis_page_has_no_small_hint_text():
    a = HTML.index('id="page-danal"')
    block = HTML[a: HTML.index('id="page-ai"', a)]
    # 只允许保留带数字的 daSheetHint；其余 da-hint 小字说明、上传提示、指标下方的说明行都不应存在
    assert block.count('class="da-hint"') == 1 and 'id="daSheetHint"' in block
    for text in ("Supports .xlsx", "Browser security requires", "Usually select", "Sum of 19 components",
                 "Major: Nitrogen", "Excluding header", "Waiting", "Please select Excel"):
        assert text not in block, text
    assert 'id="daMNumCols"' in block      # 带数字的保留


# ------------------------------------------------------------------ 改密码 / 维护窗口 / 补传状态
def test_forced_password_change_is_wired_everywhere():
    assert 'id="forcePwdOverlay"' in HTML and 'id="changePwdBox"' in HTML
    # 登录成功 / 页面刷新(/auth/me) / 任何接口返回 PASSWORD_CHANGE_REQUIRED 都会弹窗
    assert "aimsShowForcePwd(pass)" in _func("doLogin")
    assert "me.must_change_password) aimsShowForcePwd()" in HTML
    assert "PASSWORD_CHANGE_REQUIRED" in _func("aimsFetch")
    # 弹窗不能被"导航回原页面"绕过：登录成功后必须先改密，aimsAfterLogin 在改完之后才调用
    login = _func("doLogin")
    assert login.index("aimsShowForcePwd(pass); return;") < login.index("aimsAfterLogin()")
    submit = _func("aimsSubmitChangePassword")
    assert "aimsStoreTokens(data)" in submit                 # 服务端会作废旧 refresh token，必须换成新的


def test_change_password_texts_exist_in_both_languages():
    for key in ("forcePwdTitle", "forcePwdDesc", "curPwd", "newPwd", "newPwd2", "pwdPolicy", "changePwdBtn",
                "pwdMismatch", "pwdSame", "pwdChanged", "pwdCurWrong", "pwdRejected"):
        assert HTML.count(f"{key}: ") >= 2, key


def test_maintenance_window_tab_and_sync_panel_exist():
    assert "switchMaintTab('mwin',this)" in HTML and 'id="maint-mwin"' in HTML
    assert "if (tab === 'mwin') mwLoad();" in _func("switchMaintTab")
    assert "mwDev" in _func("aiBindDeviceSelects")
    assert 'id="syncBody"' in HTML and "if (id === 'comm') syncLoad();" in _func("showPage")
    for fn in ("mwCreate", "mwEnd", "mwLoad", "syncLoad"):
        _func(fn)
    assert "Cannot reach the backend — please start the backend service first." in _func("mwLoad")
