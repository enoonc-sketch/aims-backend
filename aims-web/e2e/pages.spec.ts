import { test, expect } from '@playwright/test'
import { loginOk, PASS } from './helpers'

test.skip(!PASS, '未设置 AIMS_E2E_PASS')

// 冒烟：每个已迁移页面都能打开、没有前端报错、没有失败的 API 请求（4xx/5xx）
const pages = ['dashboard', 'devices', 'calibration', 'comm', 'assets', 'alarms', 'data', 'ai', 'knowledge', 'maintenance', 'lab', 'analysis', 'templates', 'external', 'system']
for (const p of pages) {
  test(`页面可打开：${p}`, async ({ page }) => {
    const errors: string[] = []
    page.on('pageerror', e => errors.push(e.message))
    page.on('response', r => { if (r.url().includes('/api/v1/') && r.status() >= 400) errors.push(r.status() + ' ' + r.url()) })
    await loginOk(page)
    await page.goto('#/' + p)
    await page.waitForLoadState('networkidle')
    expect(errors).toEqual([])
  })
}

test('旧版深链接 #page=dev 跳到新路由', async ({ page }) => {
  await loginOk(page)
  await page.goto('#page=dev')
  await expect(page).toHaveURL(/#\/devices/)
})

test('语言切换立即生效', async ({ page }) => {
  await loginOk(page)
  await page.locator('.header .el-select').click()
  await page.getByText('English').click()
  await expect(page.getByText('Devices', { exact: true }).first()).toBeVisible()
})
