# -*- coding: utf-8 -*-
"""一次性把 frontend.html 拆成 frontend_src\\ 下的多个小文件（不改变任何一个字节的运行效果）。

拆法：把原文件按"顺序"切成若干连续片段，每段存成一个文件，manifest.json 记录拼接顺序。
拆完立刻重新拼一遍，必须和原文件逐字节一致，否则不落盘、不改动任何文件。

  python tools\\split_frontend.py          # 拆分
  python tools\\split_frontend.py --force  # 已有 frontend_src 时覆盖重拆（以当前 frontend.html 为准）

之后的日常：改 frontend_src\\ 里的文件 -> python tools\\build_frontend.py 生成 frontend.html。
"""
import json, os, re, shutil, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "frontend_src")
HTML = os.path.join(ROOT, "frontend.html")

# JS 模块：(文件名, 该模块第一行的完整文字, 该文字在脚本里第几次出现(从0数))。顺序即拼接顺序，请勿调换。
# 切口都在脚本顶层语句之间，每个文件单独都能通过 node --check；拼回去与原文件逐字节一致。
JS = [
    ('js/01-api-session/01-api-base-tokens.js', '// ===== API Bridge: connect this HTML straight to the FastAPI + DB backend =====', 0),
    ('js/01-api-session/02-login-entry-roles.js', 'function aimsGoToLogin() {', 0),
    ('js/02-login-gate.js', '// ===== 登录门禁 =====', 0),
    ('js/03-table-import.js', '// ===== Table import (批量导入): shared by Devices/Communication/Data Analysis/', 0),
    ('js/04-i18n-translations.js', '// ===== Translations =====', 0),
    ('js/05-i18n-static-pairs/01-pairs-table.js', '// ===== 静态文案逐字配对（双向切换）=====', 0),
    ('js/05-i18n-static-pairs/02-index-and-clock.js', 'var _i18nIdx = null;', 0),
    ('js/06-navigation.js', '// ===== Page Navigation =====', 0),
    ('js/07-maintenance-sync.js', '// ===== 强制改密码弹窗 + 维护窗口 + 补传/同步状态（fix-3 移植，1.0.14）=====', 0),
    ('js/08-dashboard.js', '// ===== Demo Data =====', 0),
    ('js/09-data/01-import-list.js', '// ===== 数据管理 Data (导入 / 趋势图 / 历史数据 / 云数据同步) =====', 0),
    ('js/09-data/02-trend-and-cloud.js', '// ---------- 趋势图 ----------', 0),
    ('js/10-communication.js', '// ===== Communication Center =====', 0),
    ('js/11-ai-center/01-state-and-selection.js', '// ===== AI Center <-> other menus: device search / 选型 / deep binding =====', 0),
    ('js/11-ai-center/02-helpers-and-bar.js', 'function tt(key, vars) {', 0),
    ('js/11-ai-center/03-links-and-actions.js', 'function aiRenderLinks() {', 0),
    ('js/11-ai-center/04-prediction-and-entry.js', '// ---------- Prediction ----------', 0),
    ('js/12-ai-studio/01-studio-core.js', '// ===== AI Studio: AI SOP + ROI, AI reading of Data Analysis, knowledge Q&A, Lab comparison + AI certification =====', 0),
    ('js/12-ai-studio/02-studio-devices-reading.js', '// ---------- device dropdowns -> TAG dropdowns ----------', 0),
    ('js/12-ai-studio/03-rag-and-lab.js', '// ---------- 4. Knowledge base <-> AI ----------', 0),
    ('js/12-ai-studio/04-cert-and-chat.js', 'function studioRenderLab() {', 0),
    ('js/13-ai-models/01-tabs-and-packs.js', '// ===== AI Models / Core Pack Download =====', 0),
    ('js/13-ai-models/02-engine-installers.js', 'function installPyPackage(id, btn) {', 0),
    ('js/13-ai-models/03-model-cards.js', 'var AI_KIND_BADGES = {', 0),
    ('js/14-knowledge-ops.js', '// ===== Knowledge Base =====', 0),
    ('js/15-calibration.js', '// ===== Calibration 标定管理 (1.0.13 P2) =====', 0),
    ('js/16-cloud-data/01-ext-tabs-and-sync.js', '// ===== 云数据 Cloud Data (外部数据源: 网页抓取 / 刷新 / 连续性) — 同步结果直接进入「数据管理」 =====', 0),
    ('js/16-cloud-data/02-ext-refresh-logs.js', "function extRefresh(id, btn) { cloudSync(id, btn, 'extRefreshMsg'); }", 0),
    ('js/17-system/01-tabs-and-password.js', '// ===== System =====', 0),
    ('js/17-system/02-accounts.js', '// 角色页的改密码入口：只给超级管理员看（用户管理权限），改的是当前登录账号自己的口令，', 0),
    ('js/17-system/03-permissions-profile.js', 'function permReload() {', 0),
    ('js/17-system/04-page-guard-settings.js', '// ===== 页面权限（page.*）：登录用户只能打开被授权的页面；超级管理员 / 还没有角色的老账号不受限 =====', 0),
    ('js/18-data-analysis/01-setup.js', '// ===== Data Analysis Page =====', 0),
    ('js/18-data-analysis/02-render-export.js', 'function getYCols() {', 0),
    ('js/19-templates/01-list.js', '// ==================== Template Center 模板中心（计划书第十二章） ====================', 0),
    ('js/19-templates/02-versions-save.js', 'function tplLoadVersions(id) {', 0),
    ('js/19-templates/03-import-logs.js', 'function tplShowCreateDone(){ /* 新建后列表自动刷新即可 */ }', 0),
    ('js/20-alarms.js', '// ===== Alarms (报警中心, 阶段 7) =====', 0),
    ('js/21-system-admin.js', '// ===== System: users / audit / components (阶段 7) =====', 0),
    ('js/22-init.js', '// ===== Initialize =====', 0),
]
PAGES = ["dash", "dev", "comm", "alarm", "data", "danal", "ai", "know", "maint", "asset", "lab", "calib", "tpl", "ext", "sys"]


def find(lines, pred, start=0, what=""):
    hits = [i for i in range(start, len(lines)) if pred(lines[i])]
    if len(hits) != 1:
        sys.exit(f"拆分失败：{what} 应当恰好出现 1 次，实际 {len(hits)} 次。未改动任何文件。")
    return hits[0]


def main():
    force = "--force" in sys.argv
    if os.path.isdir(SRC) and not force:
        sys.exit("frontend_src 已存在。以它为准请用 build_frontend.py；要以 frontend.html 重新拆分，请加 --force。")
    raw = open(HTML, "rb").read().decode("utf-8")           # 保留 BOM(\ufeff)
    lines = raw.splitlines(keepends=True)                    # 保留原换行
    n = len(lines)

    cuts = []  # (行号, 文件名)；文件名对应从该行开始的片段
    cuts.append((0, "html/00-head.html"))
    css_start = find(lines, lambda l: l.strip() == "<style>", what="<style>") + 1
    css_end = find(lines, lambda l: l.strip() == "</style>", what="</style>")
    cuts.append((css_start, "css/main.css"))
    cuts.append((css_end, "html/10-shell-top.html"))
    page_lines = []
    for p in PAGES:
        pat = re.compile(r'^<div class="page[^"]*" id="page-%s"' % re.escape(p))
        page_lines.append(find(lines, lambda l, pat=pat: bool(pat.match(l)), what=f"page-{p}"))
    # 第一页之前是外壳(侧栏/顶栏/锁定层)
    cuts += [(page_lines[i], f"html/pages/{PAGES[i]}.html") for i in range(len(PAGES))]
    tail_html = find(lines, lambda l: l.startswith('<div id="forcePwdOverlay"'), what="forcePwdOverlay")
    cuts.append((tail_html, "html/90-shell-bottom.html"))
    script_open = find(lines, lambda l: l.strip() == "<script>", what="<script>")
    script_close = find(lines, lambda l: l.strip() == "</script>", what="</script>")
    # shell-bottom 到 <script> 行（含）为止
    js_cuts = []
    for fname, text, nth in JS:
        hits = [i for i in range(script_open + 1, script_close) if lines[i].rstrip("\r\n") == text]
        if len(hits) <= nth:
            sys.exit(f"拆分失败：找不到 JS 切点 {text[:40]!r}（第 {nth + 1} 次出现）。frontend.html 与预期结构不同，未改动任何文件。")
        js_cuts.append((hits[nth], fname))
    if js_cuts[0][0] != script_open + 1:
        sys.exit("拆分失败：第一个 JS 模块不是紧跟 <script> 开始。未改动任何文件。")
    cuts.append((script_open + 1, None))      # 占位：shell-bottom 的结束点
    cuts += js_cuts
    cuts.append((script_close, "html/99-tail.html"))

    # 去掉占位项并按行号排序检查单调
    real = [(a, f) for a, f in cuts if f]
    real.sort(key=lambda x: x[0])
    if [a for a, _ in real] != sorted(set(a for a, _ in real)):
        sys.exit("拆分失败：切点重复或乱序。未改动任何文件。")
    parts = []
    for idx, (a, f) in enumerate(real):
        b = real[idx + 1][0] if idx + 1 < len(real) else n
        parts.append((f, "".join(lines[a:b])))

    # 先在内存里验证：重新拼起来必须逐字节相同
    if "".join(t for _, t in parts) != raw:
        sys.exit("拆分失败：重新拼接与原文件不一致（内部错误）。未改动任何文件。")

    tmp = SRC + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    for f, t in parts:
        p = os.path.join(tmp, *f.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as fh:
            fh.write(t.encode("utf-8"))
    with open(os.path.join(tmp, "manifest.json"), "w", encoding="utf-8") as fh:
        json.dump({"output": "frontend.html", "parts": [f for f, _ in parts]}, fh, ensure_ascii=False, indent=1)
    readme = os.path.join(ROOT, "tools", "frontend_README.md")
    if os.path.exists(readme):
        shutil.copyfile(readme, os.path.join(tmp, "README.md"))
    if os.path.isdir(SRC):
        shutil.rmtree(SRC)
    os.rename(tmp, SRC)
    print(f"已拆成 {len(parts)} 个文件 -> frontend_src\\（原 frontend.html 未改动，可随时重新生成）")
    for f, t in parts:
        print(f"  {len(t.encode('utf-8')):>8} B  {f}")


if __name__ == "__main__":
    main()
