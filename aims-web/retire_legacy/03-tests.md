# 旧版前端测试的处理

13 个 Python 测试文件引用了 frontend.html。按用例逐个处理，**后端用例全部保留**：

| 文件 | 处理 | 由谁接替 |
|---|---|---|
| `tests/test_frontend_gating.py` | 整个删除（22 个用例都是静态扫描 HTML） | `guards.spec.ts` 页面入口、`e2e/auth.spec.ts` 登录门禁 |
| `tests/test_frontend_i18n.py` | 整个删除 | Vue I18n 按 key 取文案；CI 加一步中英 key 对齐检查（见下） |
| `tests/test_frontend_escaping.py` | 整个删除 | `guards.spec.ts`：禁止 `v-html` / `innerHTML` |
| `tests/test_frontend_function_test.py` | 整个删除 | `tests/selftest.spec.ts`（只发 GET、判定规则、压测统计）、`e2e/selftest.spec.ts`（真实后端跑一遍自检无失败） |
| `tests/test_security_hardening.py` | 删 `test_frontend_has_no_demo_credentials`、`test_frontend_has_session_and_upload_guards`、`test_frontend_precheck_runs_before_every_table_upload` 和 `_frontend_html()`；**保留**其余 66 个（含 `test_request_body_cap_rejects_before_parsing`，它测后端） | `guards.spec.ts` 安全组 |
| `tests/test_network_fix_p1.py` | 删 3 个 `test_frontend_*`，保留 2 个启动器/代理用例 | `guards.spec.ts` 网络组 |
| `tests/test_bugfix_1_0_14.py` | 删 `test_frontend_has_single_ai_jump`（Vue 组件里不存在重复定义问题） | — |
| `tests/test_advanced_settings.py` | 删 `test_frontend_has_advanced_tab`；**保留** `test_retention_run_requires_confirm` 等后端用例 | `guards.spec.ts` |
| `tests/test_network_config_p1.py` | 删 `test_frontend_network_tab` | `guards.spec.ts` |
| `tests/test_security_check_p1.py` | 删 `test_frontend_security_tab` | `guards.spec.ts` |
| `tests/test_calibration_1013.py` | 删 `test_frontend_calibration_page_markers`；**保留** `test_lab_compare_link_unknown_without_calibration`（测后端接口） | `guards.spec.ts`、`e2e/calibration.spec.ts` |
| `tests/test_ai_traceability_1013.py` | 删 `test_frontend_diagnosis_detail_shows_versions_and_evidence` | `guards.spec.ts` |
| `tests/test_launcher_tray_p1.py` | 删 `test_frontend_handles_device_deep_link`，保留托盘用例 | `legacy-route.spec.ts`（托盘的 `#dev/<编号>`、`#alarm`、`#sys/advanced` 逐条测） |

删除后在仓库根目录跑一次：

```bash
pytest -q                                   # 后端测试应全部通过、不再引用 frontend.html
grep -rn "frontend.html" app tests tools build installer   # 只应剩 AIMS.iss 里那条清理旧文件的卸载项
```
