"""打包链回归（静态检查，不需要 Windows / GitHub）。

背景（都是真实出过的问题）：
- build_exe.bat / build_onefile.bat / BUILD_SIMPLE.bat 在打包前 `rmdir /s /q build`，而项目自己的发布脚本
  （build\\build_x64.ps1、package_release.ps1 …）就放在 build\\ 里，PyInstaller 默认工作目录也叫 build\\：
  跑一次批处理，发布脚本整个目录就没了，之后"交付包缺 build/"、发布链检查全挂；
- 批处理的兜底安装命令还在装已被 PyJWT 取代的 python-jose，兜底打出来的 EXE 一启动就缺 jwt；
- 批处理里混有单独的 LF 行，cmd.exe 在 goto/标签跳转时偶发"找不到批处理标签"；
- GitHub 工作流每次把 150~250MB 的文件夹和几百 MB 的安装包传成 Actions 产物（默认保留 90 天），
  免费账号 500MB 配额两三次就满，之后上传一律报 "Artifact storage quota has been hit"。
"""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BATS = sorted(ROOT.glob("*.bat"))
WORKFLOWS = ROOT / ".github" / "workflows"


def _text(p: Path) -> str:
    return p.read_text(encoding="utf-8", errors="replace")


def test_no_batch_file_deletes_the_project_build_folder():
    pat = re.compile(r"^\s*(?!rem\b|::)[^\n]*\b(rmdir|rd)\b[^\n]*\bbuild\b(?![\w.\-])", re.I | re.M)
    for bat in BATS:
        bad = [m.group(0).strip() for m in pat.finditer(_text(bat))]
        assert not bad, f"{bat.name} 会删除项目自己的 build\\ 目录（里面是发布脚本）：{bad}"
    assert (ROOT / "build" / "build_x64.ps1").exists()


def test_every_pyinstaller_call_in_batch_files_uses_a_separate_workpath():
    for bat in BATS:
        for line in _text(bat).splitlines():
            if re.match(r"\s*pyinstaller\s", line, re.I):
                assert "--workpath" in line, f"{bat.name}: PyInstaller 默认工作目录是 build\\，会覆盖发布脚本：{line.strip()[:90]}"


def test_batch_fallbacks_do_not_install_python_jose_and_cli_builds_include_jwt():
    for bat in BATS:
        t = _text(bat)
        assert "python-jose" not in t, f"{bat.name} 还在装已被 PyJWT 取代的 python-jose"
        for line in t.splitlines():
            if re.match(r"\s*pyinstaller\s", line, re.I) and "--hidden-import" in line:
                assert "--hidden-import jwt" in line, f"{bat.name}: 命令行兜底打包缺 jwt"


def test_batch_files_are_pure_crlf():
    for bat in BATS:
        data = bat.read_bytes()
        assert data.count(b"\n") == data.count(b"\r\n"), f"{bat.name} 混有单独的 LF 行"


def _steps_with_upload(text: str):
    """把工作流按 '      - ' 步骤切开，返回含 upload-artifact 的步骤文本。"""
    steps = re.split(r"\n(?=      - )", text)
    return [s for s in steps if "upload-artifact@" in s]


def test_every_artifact_upload_is_short_lived_and_replaces_in_place():
    for wf in (WORKFLOWS / "build-exe.yml", WORKFLOWS / "build-installer.yml"):
        ups = _steps_with_upload(_text(wf))
        assert ups, wf.name
        for step in ups:
            m = re.search(r"retention-days:\s*(\d+)", step)
            assert m and int(m.group(1)) <= 7, f"{wf.name}: upload-artifact 必须设 retention-days<=7（默认 90 天会占满配额）\n{step[:200]}"
            assert re.search(r"overwrite:\s*true", step), f"{wf.name}: 同名产物应覆盖而不是累加"


def test_installers_are_published_to_releases_by_default():
    for wf in (WORKFLOWS / "build-exe.yml", WORKFLOWS / "build-installer.yml"):
        t = _text(wf)
        assert re.search(r"permissions:\s*\n\s+contents:\s*write", t), f"{wf.name}: 发布 Release 需要 contents: write"
        assert "gh release" in t
        m = re.search(r"publish:\s*\n(?:\s+.+\n)*?\s+default:\s*(\w+)", t)
        assert m and m.group(1) == "release", f"{wf.name}: publish 默认值必须是 release（不占 Actions 产物配额）"
        assert "concurrency:" in t                       # 重复触发时不要并行跑两份大构建


def test_cleanup_workflow_exists_and_can_delete_artifacts():
    t = _text(WORKFLOWS / "cleanup-artifacts.yml")
    assert re.search(r"permissions:\s*\n\s+actions:\s*write", t)
    assert "actions/artifacts" in t and "-X DELETE" in t
    assert "workflow_dispatch" in t and "schedule" in t


# ------------------------------------------------------------------ Inno Setup 打包
INSTALLER = ROOT / "installer"


def test_batch_files_are_pure_ascii():
    """cmd.exe 用 OEM 代码页（中文系统是 GBK）读批处理：UTF-8 的中文/破折号拆开后可能出现 ^ | 等特殊字符，
    悄悄吃掉后面的命令。所以批处理必须是纯 ASCII。"""
    for bat in BATS:
        data = bat.read_bytes()
        bad = [i for i, b in enumerate(data) if b > 127]
        assert not bad, f"{bat.name} 含非 ASCII 字节（偏移 {bad[:3]}…），在中文 Windows 上可能出错"


def test_iscc_lookup_covers_per_user_installs_everywhere():
    """winget / "仅为当前用户安装"会把 Inno Setup 装到 %LOCALAPPDATA%\\Programs，只查 Program Files 会误报"找不到 ISCC"。"""
    bat = _text(ROOT / "build_installer.bat")
    assert "LOCALAPPDATA" in bat and "where ISCC.exe" in bat and "reg query" in bat and "AIMS_ISCC" in bat
    for ps in ("build_common.ps1", "dependency_check.ps1"):
        t = _text(ROOT / "build" / ps)
        assert "function Find-Iscc" in t, ps
        assert "LOCALAPPDATA" in t and "Uninstall" in t and "AIMS_ISCC" in t, ps
    common = _text(ROOT / "build" / "build_common.ps1")
    assert "Find-Iscc" in common[common.index("function Build-Installer"):]       # 实际被调用
    assert "Find-Iscc" in _text(ROOT / "build" / "dependency_check.ps1").split("function Find-Iscc")[1]


def test_powershell_scripts_have_balanced_braces():
    for ps in sorted((ROOT / "build").glob("*.ps1")):
        t = re.sub(r"<#.*?#>", "", _text(ps), flags=re.S)
        t = re.sub(r"'(?:[^']|'')*'", "''", t)
        t = re.sub(r'"(?:[^"`]|`.)*"', '""', t)
        t = re.sub(r"#[^\n]*", "", t)
        assert t.count("{") == t.count("}"), f"{ps.name}: 大括号不配平"
        assert t.count("(") == t.count(")"), f"{ps.name}: 小括号不配平"


def test_iss_architecture_directives_work_on_older_inno_setup():
    """x64compatible 是 Inno Setup 6.3 才有的写法；老版本（6.0~6.2）会报"值无效"。必须按 ISPP 的 Ver 做兜底。"""
    for iss in sorted(INSTALLER.glob("*.iss")):
        lines = _text(iss).splitlines()
        for i, line in enumerate(lines):
            if "x64compatible" in line and not line.lstrip().startswith(";"):
                window = "\n".join(lines[max(0, i - 5): i])
                assert re.search(r"#if\s+Ver\s*>=\s*0x06030000", window), \
                    f"{iss.name}:{i + 1} x64compatible 没有放在 '#if Ver >= 0x06030000' 里"
        assert re.search(r"=x64\s*$", _text(iss), re.M), f"{iss.name}: 缺少老版本 Inno 的 x64 兜底"


def test_iss_files_are_utf8_with_bom_and_icon_exists():
    """含中文的 .iss 必须带 UTF-8 BOM，否则中文被当成 ANSI 乱码甚至编译报错。"""
    for iss in sorted(INSTALLER.glob("*.iss")):
        assert iss.read_bytes()[:3] == b"\xef\xbb\xbf", f"{iss.name} 缺 UTF-8 BOM"
        for m in re.finditer(r"^SetupIconFile=(.+)$", _text(iss), re.M):
            assert (INSTALLER / m.group(1).strip().replace("\\", "/")).resolve().exists(), f"{iss.name}: 图标 {m.group(1)} 不存在"


def test_installer_version_matches_the_app_version():
    from app.deploy import APP_VERSION

    simple = _text(INSTALLER / "AIMS-Backend.iss")
    full = _text(INSTALLER / "AIMS.iss")
    assert re.search(r'#define\s+MyAppVersion\s+"%s"' % re.escape(APP_VERSION), simple), \
        f"AIMS-Backend.iss 的默认版本号和程序版本 {APP_VERSION} 不一致（以前写死 0.5.9）"
    assert re.search(r'#define\s+AppVersion\s+"%s"' % re.escape(APP_VERSION), full)
    assert "#ifndef MyAppVersion" in simple          # 可以用 /DMyAppVersion=… 覆盖


def test_exe_requirements_list_cryptography_explicitly():
    """crypto_util.py 需要 cryptography；以前靠 python-jose[cryptography] 顺带装上，换成 PyJWT 后
    requirements-exe.txt 漏了它，按这个清单装出来的 EXE 一启动就 ModuleNotFoundError。"""
    for name in ("requirements.txt", "requirements-exe.txt", "requirements-exe.lock"):
        assert re.search(r"^cryptography\b", _text(ROOT / name), re.M | re.I), f"{name} 缺 cryptography"
