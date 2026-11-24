# AIMS C++ / Qt 全量重写 — Stage 0 骨架

分支 `qt-fullrewrite`，与 Python 版（`main`）平行开发，切换前 Python 版一直可交付。
方案见仓库外 `aims-qt-fullrewrite-plan.md` §5（阶段 0 定义）。

## 目录

```
cpp/
  CMakeLists.txt          顶层工程（C++20，MSVC 2022 / GCC 13 均可）
  vcpkg.json              vcpkg 清单：drogon / gtest / nlohmann-json / sqlite3
  backend/                Drogon 最小服务：GET /health
  frontend/               Qt Widgets 最小壳：空主窗口
  tests/                  GoogleTest 冒烟：1 个用例
```

## /health 契约

与 Python 版（`app/main.py health_check`）字段一致：

```json
{"status": "ok", "version": "0.1.0-stage0"}
```

字段名与 `status` 值与 Python 版一字不差；`version` 值是 C++ 骨架自己的版本，
不冒充 Python 1.0.14。

## 构建（Linux 沙箱实测）

```bash
cmake -S cpp -B cpp/build -DCMAKE_BUILD_TYPE=Release
cmake --build cpp/build -j4
./cpp/build/tests/aims_smoke_test        # 冒烟
AIMS_CPP_PORT=18080 ./cpp/build/backend/aims_backend &
curl http://127.0.0.1:18080/health
QT_QPA_PLATFORM=offscreen ./cpp/build/frontend/aims_frontend  # 空窗口冒烟（Ctrl+C 退出）
```

系统包即可（Ubuntu 24.04 实测）：`libdrogon-dev` 1.8.7、`qt6-base-dev` 6.4.2、
`libgtest-dev` 1.14.0、`libsqlite3-dev`、`libjsoncpp-dev`。无需 vcpkg。

## 构建（Windows，CI 验证）

见 `.github/workflows/cpp-stage0-windows.yml`（只跑本分支，不动 main 的工作流）：
`windows-latest` + vcpkg（`drogon`、`gtest`）+ MSVC，编过后起服务并 `curl /health`。

注意：方案目标是 Qt 6.12 LTS；沙箱只有 Qt 6.4.2，Windows CI 用 vcpkg 的 Qt 6
（`qtbase`，版本以 vcpkg 清单为准）。Qt 小版本差异不影响阶段 0 的空壳验证。

## 阶段 0 不包含

认证、数据库（SQLite/PostgreSQL 连接层）、迁移运行器、`/auth/login` 桩、
任何业务接口——按方案，这些在阶段 0 的完整定义里，但本次只做最小技术验证
（Drogon Windows 能编过 + /health 能跑）；连接层与迁移运行器随阶段 1 的
入口条件另议，见 `aims-qt-stage0-report.md`。
