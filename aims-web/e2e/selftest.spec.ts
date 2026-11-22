import { test, expect } from '@playwright/test'
import { loginOk, PASS } from './helpers'

test.skip(!PASS, '未设置 AIMS_E2E_PASS')

test('界面自检：用当前登录身份跑一遍，没有失败项', async ({ page }) => {
  await loginOk(page)
  await page.goto('#/system?tab=selftest')
  await page.getByRole('button', { name: '开始自检' }).click()
  await expect(page.getByText(/^完成：/)).toBeVisible({ timeout: 120_000 })
  const fails = await page.locator('.el-table__row', { has: page.locator('.el-tag', { hasText: '失败' }) }).allInnerTexts()
  expect(fails, fails.join('\n')).toEqual([])
})
