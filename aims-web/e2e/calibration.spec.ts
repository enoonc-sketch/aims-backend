import { test, expect } from '@playwright/test'
import { loginOk, PASS, uid, api } from './helpers'

test.skip(!PASS, '未设置 AIMS_E2E_PASS')

test('标定：新建记录、过期标气被拦截、趋势出现、删除', async ({ page, request, baseURL }) => {
  const a = await api(request, baseURL!)
  const code = 'E2E-CAL-' + uid()
  const dev = await (await a.post('/devices', { device_code: code, name: '标定测试', protocol: 'Modbus TCP' })).json()
  try {
    await loginOk(page)
    await page.goto(`#/calibration?device=${dev.id}`)
    await page.locator('[data-testid="cal-new"]').click()

    // 过期标气：前端校验拦截（后端也会 400）
    const exp = page.locator('[data-testid="cal-gas-expires"] input, input[data-testid="cal-gas-expires"]').first()
    await exp.fill('2000-01-01')
    await exp.press('Enter')
    await page.locator('[data-testid="cal-save"]').click()
    await expect(page.getByText('标准气已过期')).toBeVisible()

    await exp.fill('')
    await exp.press('Enter')
    await page.locator('[data-testid="cal-dev-after"] input, input[data-testid="cal-dev-after"]').first().fill('0.0120')
    await page.locator('[data-testid="cal-save"]').click()
    await expect(page.getByText('已保存').first()).toBeVisible()

    const rows = page.locator('.el-card', { hasText: '标定记录' }).locator('.el-table__body .el-table__row')
    await expect(rows).toHaveCount(1)
    await expect(page.getByText('记录少于 2 条')).toBeVisible()

    // 第二条记录 → 能算出斜率
    await a.post('/calibration/', { device_id: dev.id, deviation_after: 0.02, result: 'pass', calibrated_at: new Date(Date.now() + 86400_000).toISOString() })
    await page.getByRole('button', { name: '刷新' }).first().click()
    await expect(page.getByText('漂移斜率')).toBeVisible()

    await rows.first().getByRole('button', { name: '删除' }).click()
    await page.locator('.el-message-box').getByRole('button', { name: /确定|OK/ }).click()
    await expect(page.getByText('已删除').first()).toBeVisible()
  } finally {
    await a.del('/devices/' + dev.id)
  }
})
