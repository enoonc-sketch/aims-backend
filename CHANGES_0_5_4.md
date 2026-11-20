# 0.5.4 — 桌面窗口 + 安装包（基于 0.5.3，提交 5aa90694）

1. pywebview 桌面窗口：`run_standalone.py` 改为 uvicorn 跑在后台线程、等 `/health` 就绪后在主线程开 pywebview 窗口（`_open_ui_window`）；TLS 模式、源码运行、`AIMS_OPEN_BROWSER=0`、窗口失败时的行为见代码注释。`requirements-exe.txt` / `requirements-exe.lock` 加入 `pywebview==6.2.1`（及 bottle、proxy_tools；Windows 下的 pythonnet、clr_loader），新增 `tests/test_desktop_window.py`。
2. PyInstaller：`build_exe.spec` 加 `collect_submodules('webview')` 与 `clr_loader`、`pythonnet` hiddenimports；`build_exe.bat` / `build_onefile.bat` 的命令行兜底同步加 `--hidden-import webview/clr_loader/pythonnet`；`console=True` 不变。
3. Inno Setup 安装包：新增 `installer/AIMS-Backend.iss`（安装到 `%LOCALAPPDATA%\AIMS Backend`，数据目录不变、卸载不删数据，WebView2 缺失只提示不阻止）与本地打包脚本 `build_installer.bat`；`.gitignore` 加 `installer_output/`。
4. `build-exe.yml`：在 Check output 之后用 choco 装 Inno Setup、编译安装包、检查产物，并多上传一个 `AIMS-Backend-Setup` artifact。
5. 版本号 0.5.3 → 0.5.4（`app/main.py` 三处、`.iss` 的 `MyAppVersion`），README 新增“桌面版与安装包”一节。

沿用 0.5.2 性能优化与 0.5.3 补改的全部内容，未改动。
