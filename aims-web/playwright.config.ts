import { defineConfig, devices } from '@playwright/test'

/**
 * 端到端测试：跑在真实后端上。
 *   AIMS_E2E_URL   新前端地址（默认 http://127.0.0.1:8000/app/）
 *   AIMS_E2E_USER / AIMS_E2E_PASS          已改过密码的管理员
 *   AIMS_E2E_FRESH_USER / AIMS_E2E_FRESH_PASS  可选：仍用默认密码的账号（测强制改密，会真的改掉它的密码）
 * 建议用独立的测试库：在后端设置 AUTO_INIT_DB=true + 空数据库启动。
 */
export default defineConfig({
  testDir: './e2e',
  timeout: 60_000,
  retries: process.env.CI ? 1 : 0,
  workers: 1, // 共用一个后端和数据库，串行执行
  reporter: [['list'], ['html', { open: 'never' }]],
  use: {
    baseURL: process.env.AIMS_E2E_URL || 'http://127.0.0.1:8000/app/',
    locale: 'zh-CN',
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
  projects: [{ name: 'chromium', use: { ...devices['Desktop Chrome'] } }],
})
