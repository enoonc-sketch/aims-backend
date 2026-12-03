# AIMS C++ / Qt6 工业级桌面一体化平台（v2.0.0-industrial）

本目录为 **AIMS（工业分析仪智能运维平台）** 的全量 C++20 / Qt6 桌面一体化实现：单进程内置 HTTP 业务内核（Drogon + SQLite WAL / PostgreSQL）、251 个全权限受控接口、14 个工业 HMI 业务模块、交互式 Qt Charts 实时趋势图、Modbus TCP/RTU 采集与本地 AI 推理支持。

## 架构概览

```
cpp/
  CMakeLists.txt          顶层工程（C++20，内置编译期安全加固 AIMS_HARDENING）
  vcpkg.json              vcpkg 依赖清单（drogon / gtest / nlohmann-json / sqlite3）
  app/                    单进程桌面一体化入口（Qt6 HMI + 内嵌 HTTP 内核 + 滚动日志）
  backend/                C++20 业务内核（251 路由、SQLite WAL/在线备份、Modbus、AI/RAG）
  frontend/               Qt6 Widgets 工业 HMI（ISA-101 暗色/亮色主题、14 页面、交互趋势图）
  installer/              Inno Setup 6 Windows 离线安装包与权限收紧脚本
  tests/                  GoogleTest / Qt Test / 路由权限门禁 / 阶段对比套件
  INDUSTRIAL_UPGRADE.md   工业级改造与安全加固变更清单
  SECURITY.md             安全审计记录与权限模型说明
```

## 工业级特性（v2.0.0-industrial）

- **ISA-101 风格工业 HMI**：内置中控暗色（默认）与现场亮色双主题（`Ctrl+T` 切换并持久化）；顶部实时状态栏展示内核在线状态、活动/严重告警徽章（点击直达报警中心）、当前操作员与 `F5` / `Ctrl+1~9` 快捷键；窗口几何位置自动记忆。
- **交互式工业趋势图**：支持 10,000 点高频批量滚动、框选/滚轮缩放、悬停实时数值读取、高/低/严重告警阈值参考线（Low / High / Critical）、右键一键重置缩放及导出 PNG / CSV。
- **高可靠数据持久化**：SQLite 自动启用 `WAL`、`busy_timeout=5000`、`foreign_keys=ON`、启动 `quick_check` 完整性校验、退出时 `WAL TRUNCATE` 检查点，并提供 `sqlite3_backup` 原子在线备份接口与全方法互斥锁。
- **协议与解析器加固**：修复 Modbus 线圈读取栈溢出与 Windows `SO_RCVTIMEO` 毫秒参数缺陷、TCP 分包精确读取与 MBAP 校验；修复 PDF 解压炸弹/死循环与 O(N²) 内存拷贝；实现 Windows 原生 GBK (CP936) CSV 转码与 XLSX `<t xml:space="preserve">` 完整解析。
- **桌面安全与运维**：令牌仅驻留进程内存（清理旧版明文 `QSettings` 令牌）；修复文件上传栈对象 `QFile` 双重释放隐患；内置 5 MB 滚动桌面诊断日志（`aims-desktop.log`）。

## 构建与测试

### Linux（Ubuntu 24.04 系统包）

```bash
cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
cmake --build cpp/build -j$(nproc)
ctest --test-dir cpp/build --output-on-failure
python3 cpp/tests/check_route_auth.py
```

### Windows（MSVC 2022 + vcpkg + Qt6）

```powershell
cmake -S cpp -B cpp/build -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build cpp/build --config Release
ctest --test-dir cpp/build -C Release --output-on-failure
```

详见 `cpp/docs/install.md`、`cpp/SECURITY.md` 与 `cpp/INDUSTRIAL_UPGRADE.md`。
