#!/usr/bin/env python3
"""前端 innerHTML 转义静态扫描（安全报告 L-06 ①）。

规则：每个 `.innerHTML = …` / `.innerHTML += …` 语句，动态内容必须经过
转义——语句本身（或其追溯到的变量构造、调用的 helper 函数体）必须出现
`escHtml(` 或 `tplEsc(`。清空（`''`）和纯静态内容放行。

这不是全量 XSS 证明：它只保证“拼接处有转义调用”，不保证每个字段都包
了 escHtml。新增 innerHTML 拼接时若本检查失败，先确认插值是否真需要
转义（数字/静态文案除外），再补 escHtml 或把例外写进 ALLOWLIST。

用法：python tools/check_frontend_escaping.py [--frontend PATH]
退出码：0 通过；1 有未通过的拼接（逐条打印行号）。
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ESCAPES = ("escHtml(", "tplEsc(")
# 已核查过的 helper：函数体内部对字符串字段做了转义（或只返回静态文案），
# 调用处不再重复要求 escHtml。新增 helper 先读一遍函数体再加进来。
ALLOWLIST_HELPERS = frozenset({
    "mwFmt", "mwKindLabel", "mwStatusTag", "mwRecLabel",
    "dmTrendSvg", "opts", "studioBad", "aiErr", "aiMeta",
    "extFmt", "extTag", "studioNum", "studioBy", "studioNotes",
    "card", "tk", "x", "y",
    "aiDevLink", "aiDemoNote", "tplCatOption", "pyPkgCardHtml", "dmSrcTag",
    "syncFmtLag", "fmtEngineSize", "rng", "f3", "jsSq",
    # aiSparkline：体内无 escHtml，但全文只输出数字坐标的 SVG（坐标均经
    # .toFixed(1)、W/H 常量、max/min.toFixed(2)），无任何字符串插值。
    "aiSparkline",
})


def _statement_end(src: str, i: int) -> int:
    """从 i 起找语句结束分号（深度为 0 且不在字符串/注释里）。"""
    depth = 0
    j = i
    n = len(src)
    state = None  # None | "'" | '"' | "`" | "//" | "/*"
    tmpl_depth = 0  # `...${...}` 里的 ${ 嵌套层数
    while j < n:
        c = src[j]
        nxt = src[j + 1] if j + 1 < n else ""
        if state is None:
            if c in ("'", '"'):
                state = c
            elif c == "`":
                state = "`"
            elif c == "/" and nxt == "/":
                state = "//"
            elif c == "/" and nxt == "*":
                state = "/*"
            elif c in "([{":
                depth += 1
            elif c in ")]}":
                depth -= 1
            elif c == ";" and depth == 0:
                return j + 1
        elif state in ("'", '"'):
            if c == "\\":
                j += 1
            elif c == state:
                state = None
        elif state == "`":
            if c == "\\":
                j += 1
            elif c == "`" and tmpl_depth == 0:
                state = None
            elif c == "$" and nxt == "{":
                tmpl_depth += 1
                j += 1
            elif c == "}" and tmpl_depth > 0:
                tmpl_depth -= 1
        elif state == "//":
            if c == "\n":
                state = None
        elif state == "/*":
            if c == "*" and nxt == "/":
                state = None
                j += 1
        j += 1
    return n


def _iter_inner_html_statements(src: str):
    """产出 (起始行号, 语句全文)。"""
    for m in re.finditer(r"\.innerHTML\s*\+?=", src):
        stmt_start = m.start()
        # 语句从行首的表达式开始？只取赋值号之后的部分即可判定转义。
        rhs_start = m.end()
        end = _statement_end(src, rhs_start)
        line_no = src.count("\n", 0, stmt_start) + 1
        yield line_no, src[stmt_start:end]


def _rhs_of(stmt: str) -> str:
    m = re.search(r"\.innerHTML\s*\+?=\s*(.*)", stmt, re.S)
    return m.group(1).rstrip(";").strip() if m else ""


def _function_body(src: str, name: str) -> str | None:
    m = re.search(r"function\s+" + re.escape(name) + r"\s*\(", src)
    if not m:
        m = re.search(
            r"(?:var|let|const)\s+" + re.escape(name) + r"\s*=\s*function\s*\(", src
        )
    if not m:
        return None
    brace = src.find("{", m.end())
    if brace < 0:
        return None
    depth = 0
    j = brace
    while j < len(src):
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                return src[brace:j + 1]
        j += 1
    return None



def _strip_strings(expr: str) -> str:
    """去掉字符串字面量内容（单词不被误认成变量）；模板 ${...} 内的表达式保留。"""
    out = []
    i, n = 0, len(expr)
    while i < n:
        c = expr[i]
        if c in ("'", '"'):
            q = c
            i += 1
            while i < n and expr[i] != q:
                if expr[i] == "\\":
                    i += 1
                i += 1
            i += 1
            out.append("''")
        elif c == "`":
            i += 1
            buf = []
            while i < n:
                if expr[i] == "\\":
                    i += 2
                    continue
                if expr[i] == "`":
                    i += 1
                    break
                if expr[i] == "$" and i + 1 < n and expr[i + 1] == "{":
                    depth = 1
                    j = i + 2
                    while j < n and depth:
                        if expr[j] == "{":
                            depth += 1
                        elif expr[j] == "}":
                            depth -= 1
                        j += 1
                    buf.append("${" + expr[i + 2:j - 1] + "}")
                    i = j
                    continue
                buf.append(expr[i])
                i += 1
            out.append("`" + "".join(buf) + "`")
        else:
            out.append(c)
            i += 1
    return "".join(out)


def _enclosing_function_range(src: str, pos: int) -> tuple[int, int]:
    """语句所在函数体的 [start, end)；顶层代码返回整个文件。"""
    starts = [m.start() for m in re.finditer(r"function\s+[A-Za-z_$][\w$]*\s*\(", src[:pos])]
    if not starts:
        return 0, pos
    fstart = starts[-1]
    brace = src.find("{", fstart)
    if brace < 0 or brace > pos:
        return 0, pos
    depth = 0
    j = brace
    while j < len(src):
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                return fstart, j + 1
        j += 1
    return fstart, pos

def _scan_until_top_delim(text: str, start: int) -> str:
    """从 start 扫到下一个顶层逗号或分号（字符串、括号、方括号、花括号
    内的逗号/分号不算）；返回该段声明符的值（去首尾空白）。用于
    var a = ..., b = ... 里第二个声明符的值提取。"""
    depth = 0
    i, n = start, len(text)
    while i < n:
        ch = text[i]
        if ch in ("'", '"'):
            q = ch
            i += 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 1
                i += 1
            i += 1
            continue
        if ch == "`":
            i += 1
            while i < n and text[i] != "`":
                if text[i] == "\\":
                    i += 2
                    continue
                i += 1
            i += 1
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif depth == 0 and ch in ",;":
            break
        i += 1
    return text[start:i].strip()


def _trace_identifier(src: str, name: str, before: int, hops: int = 0) -> str | None:
    """把变量回溯到它在本文件该位置之前的赋值表达式（最多 3 跳）。"""
    if hops > 3:
        return None
    # 只在语句所在函数内追溯：跨函数的同名变量（循环变量、catch 参数 e、
    # 回调参数 p 等）与这里的变量无关，以前全文件搜索会误判。
    fstart, fend = _enclosing_function_range(src, before)
    head = src[fstart:min(before, fend)]
    pieces = []
    # var/let/const 声明：第一个声明符（var NAME = ...）和逗号后的声明符
    # （var lag = ..., color = ...）都要认——后者是前一版漏掉的。
    for m in re.finditer(
        r"(?:var|let|const)\s+([^;]{1,1200})",
        head,
    ):
        decl = m.group(1)
        for dm in re.finditer(
            r"(?:^|,)\s*" + re.escape(name) + r"\s*=\s*",
            decl,
        ):
            val = _scan_until_top_delim(decl, dm.end())
            if val:
                pieces.append(val)
    for m in re.finditer(
        r"(?<![\w$.])" + re.escape(name) + r"\s*\+=\s*([^;]{1,400})", head
    ):
        pieces.append(m.group(1))
    # rows.push('<div>' + escHtml(x) + '</div>') 形式的构造也要收集。
    for m in re.finditer(
        r"(?<![\w$.])" + re.escape(name) + r"\.push\(\s*([^;]{1,400})\)", head
    ):
        pieces.append(m.group(1))
    if not pieces:
        return None
    combined = " + ".join(pieces)
    if any(e in combined for e in ESCAPES):
        return combined
    # 变量来自另一个变量时再追一跳。
    m = re.fullmatch(r"[A-Za-z_$][\w$]*", combined.strip())
    if m:
        return _trace_identifier(src, m.group(0), before, hops + 1)
    return combined


def _remove_calls(code: str, names) -> str:
    """按平衡括号删掉 names 里每个名字的完整调用（含参数）。
    旧实现用贪婪正则，贪婪匹配会吞掉相邻的原始变量
    （如 escHtml(a) + b + escHtml(c) 里 b 被一起删掉，造成漏报）。
    names 可含点号路径（如 "Math.round"）。"""
    out = []
    i, n = 0, len(code)
    while i < n:
        matched = False
        for name in names:
            parts = name.split(".")
            j = i
            ok = True
            for k, part in enumerate(parts):
                if k > 0:
                    while j < n and code[j] in " \t":
                        j += 1
                    if j >= n or code[j] != ".":
                        ok = False
                        break
                    j += 1
                    while j < n and code[j] in " \t":
                        j += 1
                m = re.match(r"[A-Za-z_$][\w$]*", code[j:])
                if not m or m.group(0) != part:
                    ok = False
                    break
                j += m.end()
            if not ok:
                continue
            while j < n and code[j] in " \t":
                j += 1
            if j >= n or code[j] != "(":
                continue
            if i > 0 and (code[i - 1].isalnum() or code[i - 1] in "_$."):
                continue
            depth = 0
            k = j
            while k < n:
                if code[k] == "(":
                    depth += 1
                elif code[k] == ")":
                    depth -= 1
                    if depth == 0:
                        break
                k += 1
            i = k + 1
            matched = True
            break
        if matched:
            continue
        out.append(code[i])
        i += 1
    return "".join(out)


def _remove_method_calls(code: str) -> str:
    """按平衡括号删掉 .name(...) 形式的方法调用（含参数）。"""
    out = []
    i, n = 0, len(code)
    while i < n:
        m = re.match(r"\.\s*([A-Za-z_$][\w$]*)\s*\(", code[i:])
        if m:
            j = i + m.end() - 1
            depth = 0
            while j < n:
                if code[j] == "(":
                    depth += 1
                elif code[j] == ")":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            i = j + 1
            continue
        out.append(code[i])
        i += 1
    return "".join(out)


def _remove_bare_calls(code: str) -> str:
    """按平衡括号删掉所有裸函数调用 name(...)（非方法调用）。
    调用点：_check_expr 里的 helper 循环已先核查过每一个 helper——
    体内无转义且非标量的会直接报错，所以走到这里的裸调用都是已核查
    安全的（白名单、标量、或体内含 escHtml/tplEsc），可以整段划掉。"""
    out = []
    i, n = 0, len(code)
    while i < n:
        m = re.match(r"([A-Za-z_$][\w$]*)\s*\(", code[i:])
        if m and not (i > 0 and (code[i - 1].isalnum() or code[i - 1] in "_$.")):
            j = i + m.end() - 1
            depth = 0
            while j < n:
                if code[j] == "(":
                    depth += 1
                elif code[j] == ")":
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            i = j + 1
            continue
        out.append(code[i])
        i += 1
    return "".join(out)


def _split_top_plus(expr: str) -> list[str] | None:
    """在顶层（括号深度 0、字符串之外）按 + 切分拼接；无顶层 + 时返回 None。
    用于 _construction_is_safe：每个操作数各自判定，条件/拼接值不互相污染。"""
    parts, depth, start, i, n = [], 0, 0, 0, len(expr)
    while i < n:
        ch = expr[i]
        if ch in ("'", '"'):
            q = ch
            i += 1
            while i < n and expr[i] != q:
                if expr[i] == "\\":
                    i += 1
                i += 1
            i += 1
            continue
        if ch == "`":
            i += 1
            while i < n and expr[i] != "`":
                if expr[i] == "\\":
                    i += 2
                    continue
                i += 1
            i += 1
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif ch == "+" and depth == 0:
            parts.append(expr[start:i])
            start = i + 1
        i += 1
    if not parts:
        return None
    parts.append(expr[start:])
    return parts


def _unwrap_parens(text: str) -> str:
    """表达式被一对匹配的括号整体包住时解包一层；否则原样返回。"""
    s = text.strip()
    if len(s) < 2 or s[0] != "(" or s[-1] != ")":
        return text
    depth = 0
    for i, ch in enumerate(s):
        if ch in ("'", '"'):
            q = ch
            j = i + 1
            while j < len(s) and s[j] != q:
                if s[j] == "\\":
                    j += 1
                j += 1
            i = j
            continue
        if ch == "`":
            j = i + 1
            while j < len(s) and s[j] != "`":
                if s[j] == "\\":
                    j += 2
                    continue
                j += 1
            i = j
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
            if depth == 0 and i < len(s) - 1:
                return text  # 首个左括号在末尾前就闭合，不是整体包住
    return s[1:-1]


def _construction_is_safe(src: str, text: str, stmt_start: int, depth: int = 0, seen=frozenset()) -> bool:
    """一段构造表达式是否只由安全原子组成：字面量、数字、i18n/转义调用、
    白名单 helper、.length/.status（数字）、对象字面量（固定表），以及
    来源不在本函数内的标识符（函数参数、回调变量——其值由调用处决定，
    本检查不妄断；若该标识符直接出现在 innerHTML 表达式里，仍由外层
    的最终兜底按未转义插值处理）。seen 用于环检测：多变量声明
    （var r = st.cmp, s = r.stats ...）里 s 的构造又引回 r，
    不算新信息，跳过而不是耗尽深度后判否。
    结构分解：三元表达式只查 then/else 分支（条件值不进 HTML，不查，
    如 var color = lag == null ? '#999' : ... 里 lag 只决定颜色，不输出）；
    顶层 + 拼接逐操作数查；整体括号解包后再查。深度预算只限制“变量→变量”
    的追溯链（结构分解不计）；上限 10 层——seen 集已防环，预算只防过长链的
    无谓展开（如 statsHtml→cv→sd→avg→sum→nums→rows 共 6 跳）。"""
    if depth > 10:
        return False
    stripped = text.strip()
    if stripped.startswith("{") and stripped.endswith("}"):
        return True  # 对象字面量：固定表，成员来自代码写死的字面量
    tern = _split_ternary(stripped)
    if tern is not None:
        # 结构分解不消耗深度预算：分支是原表达式的真子串，不会无限递归；
        # 深度预算只限制“变量→变量”的追溯链（见下面的标识符循环）。
        return all(
            _construction_is_safe(src, b, stmt_start, depth, seen)
            for b in tern[1:]
        )
    unwrapped = _unwrap_parens(stripped)
    if unwrapped != stripped:
        return _construction_is_safe(src, unwrapped, stmt_start, depth, seen)
    parts = _split_top_plus(stripped)
    if parts is not None:
        return all(
            _construction_is_safe(src, p, stmt_start, depth, seen)
            for p in parts
        )
    code = _strip_comments(_strip_strings(text))
    code = _remove_calls(
        code,
        ("escHtml", "tplEsc", "L", "t", "tf", "tt", "String", "Number") + tuple(ALLOWLIST_HELPERS),
    )
    code = re.sub(r"[A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*\.(?:length|status)\b", "", code)
    code = re.sub(r"\d+(?:\.\d+)?", "", code)
    for _m in re.finditer(r"(?<![\w$.])[A-Za-z_$][\w$]*(?!\s*\()", code):
        name = _m.group(0)
        if name in ("true", "false", "null", "undefined", "function", "if",
                    "for", "while", "switch", "catch", "return", "typeof", "new"):
            continue
        if name in seen:
            continue
        traced = _trace_identifier(src, name, stmt_start)
        if traced is None:
            continue
        if _construction_is_safe(src, traced, stmt_start, depth + 1, seen | {name}):
            continue
        return False
    return True


def _expr_is_scalar(src: str, expr: str, depth: int = 0) -> bool:
    """表达式是否恒为标量（布尔/数字）：比较恒为布尔；&&/|| 要求各分支
    标量；! 要求其后标量；单个调用看被调 helper；.length、数字字面量、
    布尔字面量为标量；裸变量、字符串、字符串拼接一律不算。"""
    if depth > 6:
        return False
    code = _strip_strings(expr).strip()
    if re.fullmatch(r"(?:true|false|null|undefined|\d+(?:\.\d+)?)", code):
        return True
    # 顶层运算符扫描（括号内不算）。
    ops = []
    d = 0
    i = 0
    while i < len(code):
        ch = code[i]
        if ch in "([{":
            d += 1
        elif ch in ")]}":
            d -= 1
        elif d == 0:
            for op in ("===", "!==", ">=", "<=", "==", "!=", "||", "&&", ">", "<"):
                if code.startswith(op, i):
                    ops.append((i, op))
                    i += len(op) - 1
                    break
        i += 1
    if ops:
        # 比较运算符：结果恒为布尔，操作数任意。
        if any(op in ("===", "!==", ">=", "<=", "==", "!=", ">", "<") for _, op in ops):
            return True
        # && / ||：各分支都要标量。
        parts, last = [], 0
        for pos, op in ops:
            parts.append(code[last:pos])
            last = pos + len(op)
        parts.append(code[last:])
        return all(_expr_is_scalar(src, p, depth + 1) for p in parts)
    if code.startswith("!"):
        return _expr_is_scalar(src, code[1:], depth + 1)
    if re.fullmatch(r"[A-Za-z_$][\w$]*\.(?:length|status)\b", code):
        return True
    m = re.fullmatch(r"([A-Za-z_$][\w$]*)\s*\((.*)\)", code, flags=re.S)
    if m:
        return _helper_returns_scalar(src, m.group(1), depth + 1)
    return False


def _helper_returns_scalar(src: str, name: str, depth: int = 0) -> bool:
    """helper 是否只返回标量（布尔/数字）：其返回值进 HTML 是安全的，
    体内没有 escHtml 也不用告警。"""
    if depth > 6:
        return False
    body = _function_body(src, name)
    if body is None:
        return False
    returns = re.findall(r"return\s+([^;]+);", body)
    if not returns:
        return False
    return all(_expr_is_scalar(src, ret, depth + 1) for ret in returns)


def _split_ternary(expr: str):
    """在顶层（括号深度 0、字符串之外）找三元 ? :，返回 (cond, then, else)；
    没有顶层三元时返回 None。旧实现用 str.find/rfind，会把字符串里或
    escHtml(...) 参数里的 ? : 当成分支切分点，造成误报。"""
    depth = 0
    i, n = 0, len(expr)
    qpos = None
    nested = 0
    while i < n:
        ch = expr[i]
        if ch in ("'", '"'):
            q = ch
            i += 1
            while i < n and expr[i] != q:
                if expr[i] == "\\":
                    i += 1
                i += 1
            i += 1
            continue
        if ch == "`":
            i += 1
            while i < n and expr[i] != "`":
                if expr[i] == "\\":
                    i += 2
                    continue
                i += 1
            i += 1
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        elif depth == 0 and ch == "?" and qpos is None:
            qpos = i
            nested = 0
        elif depth == 0 and ch == "?" and qpos is not None:
            nested += 1
        elif depth == 0 and ch == ":" and qpos is not None:
            if nested == 0:
                return expr[:qpos], expr[qpos + 1:i], expr[i + 1:]
            nested -= 1
        i += 1
    return None


def _not_value_position(code: str, pos: int) -> bool:
    """标识符出现的位置是否不是拼接值位：调用参数位（如 aiSparkline(pts)
    里的 pts——返回值由 helper 循环核查）或三元条件位（如 isAdminRole
    ? 'x' : 'y' 里的 isAdminRole——条件值本身不进 HTML）。"""
    # 找包围该位置的最内层括号。
    depth = 0
    j = pos - 1
    open_paren = -1
    while j >= 0:
        ch = code[j]
        if ch == ")":
            depth += 1
        elif ch == "(":
            if depth == 0:
                open_paren = j
                break
            depth -= 1
        j -= 1
    if open_paren >= 0:
        # 括号前是函数名 → 调用参数位。
        k = open_paren - 1
        while k >= 0 and code[k] in " \t":
            k -= 1
        if k >= 0 and (code[k].isalnum() or code[k] in "_$."):
            return True
        # 分组括号内含顶层 ?，且标识符在 ? 之前 → 三元条件位。
        close = open_paren
        d = 0
        while close < len(code):
            if code[close] == "(":
                d += 1
            elif code[close] == ")":
                d -= 1
                if d == 0:
                    break
            close += 1
        inner = code[open_paren + 1:close]
        tern = _split_ternary(inner)
        if tern is not None:
            cond_end = open_paren + 1 + len(tern[0])
            if pos < cond_end:
                return True
        return False
    # 无包围括号：标识符（连同其属性链）后紧跟顶层 ? → 三元条件位。
    k = pos
    while k < len(code) and (code[k].isalnum() or code[k] in "_$."):
        k += 1
    while k < len(code) and code[k] in " \t":
        k += 1
    if k < len(code) and code[k] == "?":
        return True
    return False


def _strip_comments(code: str) -> str:
    """去掉 // 与 /* */ 注释。调用前字符串已由 _strip_strings 剥离，
    所以这里的 // 不会是 URL 里的一部分。注释里的点名（如 alarm.ack）
    不是代码，不应按属性读取判定。"""
    out = []
    i, n = 0, len(code)
    while i < n:
        if code.startswith("//", i):
            j = code.find("\n", i)
            i = n if j < 0 else j
            continue
        if code.startswith("/*", i):
            j = code.find("*/", i + 2)
            i = n if j < 0 else j + 2
            continue
        out.append(code[i])
        i += 1
    return "".join(out)


def _chain_end(code: str, start: int) -> int:
    """标识符（含 .属性链 与 [...] 索引）的结束位置。方法调用不算进链：
    .name( 是调用（接收者另行判定），只有 .name（非调用）才是属性读取。"""
    j, n = start, len(code)
    m = re.match(r"[A-Za-z_$][\w$]*", code[j:])
    if not m:
        return j
    j += m.end()
    while True:
        k = j
        while k < n and code[k] in " \t":
            k += 1
        if k < n and code[k] == ".":
            k += 1
            while k < n and code[k] in " \t":
                k += 1
            m2 = re.match(r"[A-Za-z_$][\w$]*", code[k:])
            if not m2:
                break
            after = k + m2.end()
            p = after
            while p < n and code[p] in " \t":
                p += 1
            if p < n and code[p] == "(":
                break  # .name( 是方法调用，链到此为止
            j = after
            continue
        if k < n and code[k] == "[":
            depth = 0
            p = k
            while p < n:
                if code[p] == "[":
                    depth += 1
                elif code[p] == "]":
                    depth -= 1
                    if depth == 0:
                        break
                p += 1
            j = p + 1
            continue
        break
    return j


# 只返回数字/布尔、或返回值仅由接收者决定的方法：其实参的值不进 HTML
#（如 Math.round(gap) 只取整，.toFixed(4) 只格式化接收者，.indexOf(x)
# 只返回下标）。注意 .replace/.slice/.split 不在此列：前者替换串会进
# 结果，字符串版 slice/split 的接收者值会流进结果。
_SAFE_METHOD_ARGS = frozenset({
    "round", "floor", "ceil", "max", "min", "abs", "sign", "trunc",
    "toFixed", "toPrecision", "toExponential", "toLocaleString",
    "indexOf", "lastIndexOf", "charAt", "charCodeAt", "codePointAt",
    "getTime", "getFullYear", "getMonth", "getDate", "getDay",
    "getHours", "getMinutes", "getSeconds", "getMilliseconds",
    "join", "concat", "push", "unshift", "splice", "sort", "reverse",
    "includes", "startsWith", "endsWith", "localeCompare",
})

_COLLECTION_METHODS = frozenset({
    "map", "filter", "forEach", "find", "findIndex", "some", "every",
    "reduce", "reduceRight", "indexOf", "lastIndexOf", "join",
    "includes", "sort", "concat", "push", "unshift", "splice",
})


def _is_collection_use(code: str, end: int) -> bool:
    """end 处的表达式是否只是被当作集合来迭代/查找（.map/.filter/…
    的接收者，或 (X || []).map 里的 X）：集合本身的值不进 HTML，
    进 HTML 的是回调体内的拼接（同一语句里另行检查）。"""
    j, n = end, len(code)
    guard = 0
    while j < n and guard < 40:
        guard += 1
        while j < n and code[j] in " \t":
            j += 1
        if j >= n:
            return False
        m = re.match(r"\.\s*([A-Za-z_$][\w$]*)\s*\(", code[j:])
        if m:
            return m.group(1) in _COLLECTION_METHODS
        if code.startswith("||", j) or code.startswith("&&", j):
            j += 2
            while j < n and code[j] in " \t":
                j += 1
            if code.startswith("[]", j):
                j += 2
                continue
            if code[j] in ("'", '"'):
                q = code[j]
                j += 1
                while j < n and code[j] != q:
                    j += 1
                j += 1
                continue
            if code[j] == "(":
                depth = 0
                while j < n:
                    if code[j] == "(":
                        depth += 1
                    elif code[j] == ")":
                        depth -= 1
                        if depth == 0:
                            break
                    j += 1
                j += 1
                continue
            j = _chain_end(code, j)
            continue
        if code[j] in ")]":
            j += 1
            continue
        return False
    return False


def _in_ternary_condition(code: str, start: int) -> bool:
    """标识符是否处在三元表达式的条件部分（条件值本身不进 HTML）。
    从标识符链尾往后走：先遇到顶层 ?（排除 ?. 与 ??）即条件；先遇到
    : ; , 或块闭合即不是。顶层 ) 直接跳过——条件常被括号包住
    （(a + b > 0) ? x : y），? 在右括号之后。注意：不能复用
    _not_value_position——它会把 .map 回调体内的全部内容都当成
    “调用参数位”而放过。"""
    j, n = _chain_end(code, start), len(code)
    depth = 0
    while j < n:
        ch = code[j]
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            if depth == 0:
                if ch == ")":
                    j += 1  # 包住条件的右括号，继续往后找 ?
                    continue
                return False
            depth -= 1
        elif depth == 0 and ch == "?":
            nxt = code[j + 1] if j + 1 < n else ""
            if nxt in (".", "?"):
                j += 1
                continue
            return True
        elif depth == 0 and ch in ":;,":
            return False
        j += 1
    return False


def _is_comparison_operand(code: str, start: int, end: int) -> bool:
    """标识符是否处在比较运算的操作数位（a === b 里的 a/b：比较结果是
    布尔值，操作数本身不进 HTML）。向前看链尾后是否紧跟比较符，向后
    看链首前是否紧跟比较符（排除 => 箭头）。"""
    j, n = end, len(code)
    while j < n and code[j] in " \t":
        j += 1
    for op in ("===", "!==", ">=", "<=", "==", "!=", ">", "<"):
        if code.startswith(op, j):
            return True
    k = start - 1
    while k >= 0 and code[k] in " \t":
        k -= 1
    if k < 0:
        return False
    for op in ("===", "!==", ">=", "<=", "==", "!=", ">", "<"):
        if code[max(0, k - len(op) + 1):k + 1] == op:
            if op in (">", "<") and k - len(op) >= 0 and code[k - len(op)] == "=":
                continue  # => 箭头函数，不是比较
            return True
    return False


def _is_index_key(code: str, start: int) -> bool:
    """标识符是否处在 [...] 索引括号里（mark[f.severity] 里的 f.severity、
    stored[r.id] 里的 r.id：索引键不是 HTML 值，值是整个 a[b]，另行检查）。"""
    depth = 0
    j = start - 1
    while j >= 0:
        ch = code[j]
        if ch == "]":
            depth += 1
        elif ch == "[":
            if depth == 0:
                return True
            depth -= 1
        elif ch in "+;," and depth == 0:
            return False
        elif ch == "(" and depth == 0:
            return False
        j -= 1
    return False


def _is_assignment_target(code: str, end: int) -> bool:
    """链尾后是否紧跟赋值号 =（不是 ==/===/=>）：赋值左值本身不进 HTML。"""
    j, n = end, len(code)
    while j < n and code[j] in " \t":
        j += 1
    if j >= n or code[j] != "=":
        return False
    nxt = code[j + 1] if j + 1 < n else ""
    return nxt not in ("=", ">")


def _is_single_ref_rhs(code: str, start: int, end: int) -> bool:
    """标识符是否是一个赋值的整个右值（var h = r._h; / x = y;）：把一个
    对象/值存起来本身不进 HTML，其使用处另行检查。右值后须紧跟 ; 或 ,。"""
    k = start - 1
    while k >= 0 and code[k] in " \t":
        k -= 1
    if k < 0 or code[k] != "=":
        return False
    if k > 0 and code[k - 1] in ("=", "!", "<", ">"):
        return False  # ==/!=/<=/>=，不是赋值
    j, n = end, len(code)
    while j < n and code[j] in " \t":
        j += 1
    return j >= n or code[j] in ";,"


def _is_safe_method_arg(code: str, start: int) -> bool:
    """标识符是否在“返回值仅由接收者决定”的方法调用的实参里
    （如 Math.round(gap)、x.toFixed(4)：实参值不进 HTML）。
    注意：只认直接实参——若标识符在 function 表达式体内则不是实参。"""
    # 找包围该位置的最内层括号。
    depth = 0
    j = start - 1
    open_paren = -1
    while j >= 0:
        ch = code[j]
        if ch == ")":
            depth += 1
        elif ch == "(":
            if depth == 0:
                open_paren = j
                break
            depth -= 1
        j -= 1
    if open_paren < 0:
        return False
    # 括号内、标识符之前若有 function/=>，说明它在回调体内，不是实参。
    if re.search(r"\bfunction\b|=>", code[open_paren:start]):
        return False
    # 括号前是 .方法名( 形式，且方法在安全表里。
    m = re.search(r"\.\s*([A-Za-z_$][\w$]*)\s*$", code[:open_paren])
    return bool(m and m.group(1) in _SAFE_METHOD_ARGS)


def _index_params(code: str) -> set:
    """集合方法回调的第二个参数名（.map(function(x, i) 里的 i）：数组下标，
    恒为数字，进 HTML 是安全的。"""
    out = set()
    for m in re.finditer(
        r"\.(?:map|forEach|filter|find|findIndex|some|every)\s*\(\s*"
        r"(?:function\s*)?\(?\s*[A-Za-z_$][\w$]*\s*,\s*([A-Za-z_$][\w$]*)",
        code,
    ):
        out.add(m.group(1))
    return out


def _check_expr(src: str, expr: str, stmt_start: int, depth: int = 0) -> str | None:
    """表达式是否通过转义检查；返回 None 表示通过，否则返回失败原因。"""
    expr = expr.strip()
    if expr in ("''", '""', "``"):
        return None
    # 注意：这里不做“语句里出现一次 escHtml 就全过”的毯式放行——同条语句
    # 里其它未转义字段必须由下面的逐项检查覆盖（如 escHtml(a) + b 里的 b）。
    # 三元表达式：then/else 两分支各自检查；条件分支的值不进 HTML，不查。
    _tern = _split_ternary(expr)
    if _tern is not None:
        for branch in _tern[1:]:
            err = _check_expr(src, branch, stmt_start, depth + 1)
            if err:
                return err
        return None
    # 裸变量：追溯赋值处。
    if re.fullmatch(r"[A-Za-z_$][\w$]*", expr):
        traced = _trace_identifier(src, expr, stmt_start)
        if traced is None:
            return f"变量 {expr} 找不到赋值处，无法确认是否转义"
        if _construction_is_safe(src, traced, stmt_start, depth + 1):
            return None
        return f"变量 {expr} 的构造里没有 escHtml/tplEsc"
    # 其它表达式（含拼接、函数调用）：先看有没有可追溯的裸变量。
    # 注意：字符串里的单词（如 'text-align' 里的 text、'chat-msg' 里的 msg）
    # 不是变量，先剥离字符串再找标识符；注释里的点名也不是代码。
    code = _strip_comments(_strip_strings(expr))
    # 纯方法链：顶层无 + 拼接、且 .map 的回调是白名单 helper 时通过——
    # HTML 由该 helper 内部产生（如 pkgs.filter(...).map(pyPkgCardHtml).join('')）。
    # 内联回调体内的拼接不在此列，继续由后面的检查覆盖。
    _depth = 0
    _has_top_plus = False
    for _ch in code:
        if _ch in "([{":
            _depth += 1
        elif _ch in ")]}":
            _depth -= 1
        elif _ch == "+" and _depth == 0:
            _has_top_plus = True
            break
    if not _has_top_plus:
        _map_cbs = re.findall(r"\.map\s*\(\s*([A-Za-z_$][\w$]*)", code)
        # .map(escHtml) / .map(tplEsc) 同样安全：每个元素都经转义。
        _safe_cbs = ALLOWLIST_HELPERS | {"escHtml", "tplEsc"}
        if _map_cbs and all(cb in _safe_cbs for cb in _map_cbs):
            return None
        # .map 的内联回调体是单个白名单 helper 调用时同样通过。
        _map_inline = re.findall(
            r"\.map\s*\(\s*function\s*\([^)]*\)\s*\{\s*return\s+([A-Za-z_$][\w$]*)\s*\(", code
        )
        if _map_inline and all(cb in _safe_cbs for cb in _map_inline):
            return None
    # 白名单 helper 的整个调用（含参数）先划掉：参数里的变量由 helper 体内
    # 的转义负责，不在这里追溯（如 opts(keep || 'engineer') 里的 keep）。
    _helper_spans = []
    for _name in ALLOWLIST_HELPERS:
        for _m in re.finditer(r"(?<![\w$.])" + re.escape(_name) + r"\s*\(", code):
            _depth = 0
            _j = _m.end() - 1
            while _j < len(code):
                if code[_j] == "(":
                    _depth += 1
                elif code[_j] == ")":
                    _depth -= 1
                    if _depth == 0:
                        break
                _j += 1
            _helper_spans.append((_m.start(), _j + 1))
    for _m in re.finditer(r"(?<![\w$.])[A-Za-z_$][\w$]*(?!\s*\()", code):
        name = _m.group(0)
        if name in ("true", "false", "null", "undefined"):
            continue
        if any(a <= _m.start() < b for a, b in _helper_spans):
            continue
        # .length / .status 可证明是数字，不追溯其所属变量。
        _after = code[_m.end():]
        if re.match(r"\.(?:length|status)(?![\w$])", _after):
            continue
        # 调用参数位 / 三元条件位：值本身不进 HTML，不按拼接值追溯。
        if _not_value_position(code, _m.start()):
            continue
        traced = _trace_identifier(src, name, stmt_start)
        if traced is not None and not _construction_is_safe(src, traced, stmt_start, depth + 1):
            return f"变量 {name} 的构造里没有 escHtml/tplEsc"
    # 函数调用：helper 体内必须有转义，或在白名单里。方法调用（.map/.join
    # 等）不是 helper，不参与这一步。内置对象/函数（Date、JSON、Math 等）
    # 返回标量或已格式化值，不按 helper 检查。
    for _m in re.finditer(r"(?<![\w$.])([A-Za-z_$][\w$]*)\s*\(", code):
        name = _m.group(1)
        if name in ("escHtml", "tplEsc", "L", "t", "tf", "tt", "String", "Number",
                    "function", "if", "for", "while", "switch", "catch", "return",
                    "Date", "JSON", "Math", "Array", "Object", "Boolean",
                    "parseInt", "parseFloat", "encodeURIComponent",
                    "decodeURIComponent", "isNaN", "isFinite"):
            continue
        if re.search(r"\bnew\s+$", code[:_m.start()]):
            continue  # new Date(...) / new X(...)：构造函数，不是 helper
        # .filter/.find/.some/.every 的回调是谓词（返回布尔值），不是 HTML
        # 构造器，不按 helper 检查——包括写在内联函数里的谓词调用。
        _in_pred = False
        for _pm in re.finditer(r"\.(?:filter|find|some|every)\s*\(", code):
            _d, _j = 0, _pm.end() - 1
            while _j < len(code):
                if code[_j] == "(":
                    _d += 1
                elif code[_j] == ")":
                    _d -= 1
                    if _d == 0:
                        break
                _j += 1
            if _pm.start() <= _m.start() <= _j:
                _in_pred = True
                break
        if _in_pred:
            continue
        if name in ALLOWLIST_HELPERS:
            continue
        body = _function_body(src, name)
        if body is None:
            return f"调用了未核查的 helper {name}(…)：先确认其体内转义再加进白名单"
        if not any(e in body for e in ESCAPES):
            # 只返回布尔/数字的 helper（如 aimsCanAck）不产生 HTML，不用转义。
            if _helper_returns_scalar(src, name):
                continue
            return f"helper {name}(…) 体内没有 escHtml/tplEsc"
    # 纯白名单 helper 调用（可带 .map/.filter/.join 等方法链）直接通过：
    # HTML 由该 helper 内部产生，体内转义已在白名单准入时核查过。
    # 注意：这里划掉全部裸调用——helper 循环已先核查过每一个 helper，
    # 体内无转义且非标量的会直接报错，所以剩下的裸调用都是安全的。
    rest = _remove_bare_calls(code)
    rest = _remove_method_calls(rest)
    rest = re.sub(r"\b(?:Math|JSON)\b", "", rest)  # 方法调用删掉后剩下的命名空间
    rest = re.sub(r"('([^'\\]|\\.)*'|\"([^\"\\]|\\.)*\"|`([^`\\]|\\.)*`)", "", rest)
    if not re.search(r"[A-Za-z_$]", rest):
        return None
    # 剩下的裸标识符（数字字段、长度等）无法静态证明是数字——只要语句里
    # 既无转义、又含变量插值，就要求人工确认：这里放行已核查过的形态
    #（纯字面量 / i18n / 数字字面量），其余一律失败。
    if re.fullmatch(r"('([^'\\]|\\.)*'|\"([^\"\\]|\\.)*\"|`([^`\\]|\\.)*`|\d+(\.\d+)?)(\s*\+\s*('([^'\\]|\\.)*'|\"([^\"\\]|\\.)*\"|`([^`\\]|\\.)*`|\d+(\.\d+)?|L\([^)]*\)|t\([^)]*\)|tf\([^)]*\)|tt\([^)]*\)))*", expr):
        return None
    # 兜底：去掉已确认安全的调用名（i18n、转义函数、白名单 helper）与可证明
    # 是数字的属性（x.length、r.status，含 a.b.length 链式）后，逐个看剩下的标识符：
    #  - x.field（属性读取，非方法调用）：服务端数据直接进 HTML，必须转义；
    #  - x.method(...)：回调由前面的检查覆盖；
    #  - 裸变量：构造安全才放行。
    # 下面的跳过规则只认“值本身不进 HTML”的位置：三元条件位、比较操作数位、
    # !/!! 布尔位、&& 左操作数（只用真假值）、集合方法接收者、[...] 索引键、
    # 数值方法实参、.map 回调的下标参数。回调体内的拼接仍由本循环检查
    #（不用 _not_value_position——它会把 .map 回调体全部当成调用参数位）。
    rest2 = _remove_bare_calls(code)
    rest2 = re.sub(r"\b(?:Math|JSON)\b", "", rest2)
    rest2 = re.sub(r"[A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*\.(?:length|status)\b", "", rest2)
    _idx_params = _index_params(code)
    # function(c, i) 参数列表里的名字是声明，不是插值。
    _param_spans = [(m.start(), m.end()) for m in re.finditer(r"function\s*\([^)]*\)", rest2)]
    for _m in re.finditer(r"[A-Za-z_$][\w$]*", rest2):
        _name = _m.group(0)
        if any(a <= _m.start() < b for a, b in _param_spans):
            continue
        if _name in ("true", "false", "null", "undefined", "function", "if",
                     "for", "while", "switch", "catch", "return", "typeof",
                     "new", "var", "let", "const", "else", "in", "of",
                     "instanceof", "void", "delete"):
            continue
        if _m.start() > 0 and rest2[_m.start() - 1] == ".":
            continue  # 属性/方法名本身：属主已在上面判定
        if _name in _idx_params:
            continue  # .map(function(x, i) 里的 i：数组下标，恒为数字
        _end = _chain_end(rest2, _m.start())
        if _in_ternary_condition(rest2, _m.start()):
            continue  # 三元条件位：条件值不进 HTML
        if _is_comparison_operand(rest2, _m.start(), _end):
            continue  # 比较操作数位：结果是布尔值，操作数不进 HTML
        # !/!! 前缀：布尔化，值不进 HTML。
        _k = _m.start() - 1
        while _k >= 0 and rest2[_k] in " \t":
            _k -= 1
        if _k >= 0 and rest2[_k] == "!":
            continue
        # && 左操作数：只用其真假值；若为假，流出的只是 falsy 值
        # （false/0/''/null/undefined/NaN），不是可注入字符串。注意 ||
        # 左操作数不能跳过——为真时其完整值会流出。
        _j = _end
        while _j < len(rest2) and rest2[_j] in " \t":
            _j += 1
        if rest2.startswith("&&", _j):
            continue
        if _is_collection_use(rest2, _end):
            continue  # 集合方法接收者（rows.map / (f.components || []).map）
        if _is_index_key(rest2, _m.start()):
            continue  # [...] 索引键：键不是值
        if _is_assignment_target(rest2, _end):
            continue  # 赋值左值：左值本身不进 HTML
        if _is_single_ref_rhs(rest2, _m.start(), _end):
            continue  # 单引用赋值右值：存起来，不进 HTML
        if _is_safe_method_arg(rest2, _m.start()):
            continue  # 数值方法实参：实参值不进 HTML
        _prop = re.match(r"\.\s*([A-Za-z_$][\w$]*)", rest2[_m.end():])
        if _prop:
            _after_prop = rest2[_m.end() + _prop.end():]
            if not _after_prop.lstrip().startswith("("):
                return "拼接里有未转义的变量/属性插值"
            continue
        _traced = _trace_identifier(src, _name, stmt_start)
        if _traced is None or not _construction_is_safe(src, _traced, stmt_start, depth + 1):
            return "拼接里有未转义的变量/属性插值"
    return None


def check_frontend(path: Path) -> list[str]:
    src = path.read_text(encoding="utf-8")
    problems = []
    for line_no, stmt in _iter_inner_html_statements(src):
        rhs = _rhs_of(stmt)
        # 追溯上限用语句末尾：.map 回调体内声明的变量（如 var color =
        # lag == null ? ...）在语句起始位置之后，只搜语句之前会永远
        # 找不到（traced=None → 误报）。语句末尾仍在同一函数内。
        stmt_pos = src.find(stmt)
        err = _check_expr(src, rhs, stmt_pos + len(stmt))
        if err:
            problems.append(f"{path}:{line_no}: {err} :: {stmt.strip()[:160]}")
    return problems


def main(argv: list[str]) -> int:
    path = Path(argv[0]) if argv else Path(__file__).resolve().parent.parent / "frontend.html"
    problems = check_frontend(path)
    if not problems:
        print(f"OK: frontend innerHTML escaping scan passed ({path})")
        return 0
    print(f"FAIL: {len(problems)} innerHTML 拼接未通过转义检查：")
    for p in problems:
        print("  " + p)
    return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
