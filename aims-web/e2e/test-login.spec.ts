import { test, expect } from '@playwright/test'

// 只在后端开着测试模式时运行：AIMS_E2E_TEST_ADMIN=1
test.skip(process.env.AIMS_E2E_TEST_ADMIN !== '1', '后端未开启 TEST_ADMIN_DEFAULT')

test('admin 一键登录，不要求改密', async ({ page }) => {
  await page.goto('#/login')
  await page.locator('[data-testid="login-test-admin"]').click()
  await expect(page).toHaveURL(/#\/dashboard/)
})

// 不同角色看到的东西不一样：只读用户没有“新增设备”，操作员能确认但不能解决报警
test('只读用户看不到写操作按钮', async ({ page }) => {
  await page.goto('#/login')
  await page.locator('[data-testid="login-test-viewer"]').click()
  await page.goto('#/devices')
  await expect(page.locator('[data-testid="dev-add"]')).toBeHidden()
})

test('维护员能新建标定，操作员不能', async ({ page }) => {
  for (const [user, visible] of [['maintainer', true], ['operator', false]] as const) {
    await page.goto('#/login')
    await page.evaluate(() => localStorage.clear())
    await page.goto('#/login')
    await page.locator(`[data-testid="login-test-${user}"]`).click()
    await expect(page).toHaveURL(/#\/dashboard/)
    await page.goto('#/calibration')
    const btn = page.locator('[data-testid="cal-new"]')
    visible ? await expect(btn).toBeVisible() : await expect(btn).toBeHidden()
  }
})
