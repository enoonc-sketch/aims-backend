# AIMS 工业软件级改造与加固报告（v2.0.0-industrial）

本文档记录本次面向工业现场（中控室 7×24 运行、多协议采集、Windows 中文现场环境、严苛安全与稳定性要求）实施的全部代码级改造、缺陷修复与验证状态。

## 一、致命稳定性与安全缺陷修复（Critical Fixes）

| 级别 | 模块 | 发现的真实隐患 | 本次修复 |
|---|---|---|---|
| **高危（崩溃）** | `cpp/frontend/src/api_client.cpp` | `upload()` 将栈对象 `QFile file(filePath)` 通过 `file.setParent(multi)` 挂到异步 `QNetworkReply` 对象树下，函数返回后触发双重释放 / 堆破坏崩溃 | 改为堆分配 `new QFile(filePath, multi)`，由 `QHttpMultiPart` 统一托管生命周期 |
| **高危（内存溢出）** | `cpp/backend/src/modbus_client.cpp` | `read_bits()` 允许 `count <= 2000`，但栈缓冲区仅 `uint8_t buf[250]`；`libmodbus` 按每 bit 1 字节写入，读取 >250 线圈时发生栈缓冲区溢出 | 改为 `std::vector<uint8_t> buf(count, 0)` 动态定长缓冲 |
| **高危（越界读 + Win 缺陷）** | `cpp/backend/src/modbus_client.cpp` | ① TCP 回退仅单次 `recv()`，未校验 `9 + expected_bytes <= n`，分包或异常帧会读取未初始化栈内存并污染工艺读数；② Windows Winsock2 的 `SO_RCVTIMEO` 接收 `DWORD` 毫秒而非 `struct timeval`，导致 3s 超时被误解为 3ms | 实现 `recv_exact()` 分包精确读取、完整 MBAP 头部校验（TID/ProtocolID/Length/UnitID）、递增原子 TID、地址越界检查，并在 `#ifdef _WIN32` 下使用 `DWORD` 毫秒超时 |
| **高危（DoS / 死循环）** | `cpp/backend/src/pdf_text.cpp` | ① `inflate_stream()` 无解压上限，恶意 PDF 可触发 OOM 解压炸弹；② 截断流返回 `Z_BUF_ERROR` 且无输出推进时陷入死循环；③ 每个流执行 `raw.substr(0, s)` 造成 O(N²) 内存拷贝；④ `excerpt.substr(0, 500)` 可能截断中文 UTF-8 字符 | 限制单流 16 MB / 总文本 8 MB / 2,000 流；检测无进度 `Z_BUF_ERROR` 立即退出；改用 1 KB `string_view` 回溯；新增 `utf8_safe_prefix()` |
| **高危（安全 + 兼容性）** | `cpp/backend/src/table_import.cpp` | ① `inflate_bytes()` 直接按不可信 ZIP 头部 `expected` 预分配内存；② 未拦截 `..` 路径穿越条目；③ Windows 下 `gbk_to_utf8()` 直接返回 `false`，无法导入中文 Excel 导出的 GBK CSV；④ 未识别 `<t xml:space="preserve">` 导致含空格单元格丢失 | 分块受限解压（64 MB 上限）；拒绝路径穿越条目；使用 Win32 `MultiByteToWideChar(936)` 实现 Windows 原生 GBK→UTF-8；支持带属性的 `<t ...>` 标签 |
| **高危（并发数据竞争）** | `cpp/backend/src/db.cpp` | `SqliteDb`/`PgDb` 跨 Drogon 多线程共享，缺少互斥锁导致 `last_error_` 数据竞争与事务交叉；SQLite 未开启 `WAL` 与 `busy_timeout`，并发读写易触发 `SQLITE_BUSY` | 为 `SqliteDb`/`PgDb` 增加 `std::recursive_mutex`；启用 `WAL`、`synchronous=NORMAL`、`busy_timeout=5000`、16 MB 缓存、启动 `quick_check(1)` 完整性检查、析构 `WAL TRUNCATE` 检查点与 `sqlite3_backup` 原子在线备份接口 `backup_to()` |
| **中危（令牌安全与溢出）** | `cpp/frontend/src/api_client.cpp` | `access_token` / `refresh_token` 明文写入 `QSettings`（Windows 注册表）；`scheduleRefresh()` 中 `static_cast<int>(wait)` 在长有效期时可能 32 位整数溢出 | 令牌仅驻留进程内存并清理旧版注册表残留；对刷新间隔做 `[5s, 24h]` 钳位；新增 `connectionStatusChanged` 连接健康信号 |

## 二、工业级 HMI / SCADA 交互体验升级

1. **ISA-101 风格工业主题引擎**（新增 `cpp/frontend/src/industrial_theme.h/.cpp`）：
   - 提供 **暗色中控（Dark Control Room，默认）** 与 **亮色现场（Bright Field Daylight）** 双模式，`QSettings` 持久化。
   - 采用低饱和度深灰蓝背景，确保正常（翠绿 `#10B981`）、预警（琥珀 `#F59E0B`）、严重告警（绯红 `#EF4444`）在 12 小时值班中一眼可辨。
2. **工业主窗口升级**（`cpp/frontend/src/main_window.h/.cpp`）：
   - **顶部 SCADA 状态栏**：品牌标识、当前模块标题、实时内核连接状态徽章、每 5 秒轮询的活动/严重告警徽章（点击直达报警中心，托盘图标随严重告警变红）、当前操作员徽章、一键刷新与主题切换。
   - **操作员快捷键**：`F5` / `Ctrl+R` 刷新当前页、`Ctrl+1`~`Ctrl+9` 切换核心模块、`Ctrl+T` 切换主题。
   - **窗口状态记忆**：自动保存与恢复多屏窗口几何位置。
3. **工业认证登录卡片**（`cpp/frontend/src/login_dialog.h/.cpp`）：
   - 密码显隐切换、折叠式「高级连接设置」、内联状态错误条、回车键流转。
4. **交互式工业趋势图**（`cpp/frontend/src/trend_chart.h/.cpp`）：
   - 保持 10,000 点批量滚动性能；新增框选缩放、滚轮缩放、鼠标悬停数值读取、Low / High / Critical 告警阈值参考线，以及右键重置缩放、切换抗锯齿、导出 PNG 与 CSV。
5. **现场可运维性**（`cpp/app/src/main.cpp`）：
   - 内置 5 MB 自动滚动桌面诊断日志（`aims-desktop.log`），并将底层启动诊断输出收敛至 `AIMS_DIAG=1` 环境变量控制。

## 三、验证状态说明

- **已完成（本沙箱实测）**：
  - `python3 cpp/tests/check_route_auth.py`：251/251 路由权限校验通过。
  - `g++ -std=c++20 -Wall -Wextra` 独立编译与单元测试：验证 `pdf_text.cpp`（正常 PDF、解压炸弹拦截、截断流防死循环、中文 UTF-8 安全截断）与 `modbus_client.cpp`（无 `libmodbus` 回退路径、越界地址拦截、MBAP 帧解析）。
- **需在目标环境（Windows MSVC + Qt6 + Drogon CI）执行**：
  - 全量 CMake 构建与 `ctest`（含 `aims_frontend_test`、`aims_authz_test`、`test_stage2/3/4`）。
  - Windows 安装包构建（`cpp/installer/package-windows.ps1`）与代码签名。
