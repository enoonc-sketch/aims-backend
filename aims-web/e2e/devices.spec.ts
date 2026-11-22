import { test, expect } from '@playwright/test'
import { loginOk, field, PASS, uid, api } from './helpers'

test.skip(!PASS, '未设置 AIMS_E2E_PASS')

test('设备：新增 → 搜索 → 编辑 → 删除', async ({ page, request, baseURL }) => {
  const code = 'E2E-' + uid()
  const a = await api(request, baseURL!)
  try {
    await loginOk(page)
    await page.goto('#/devices')

    await page.locator('[data-testid="dev-add"]').click()
    const dlg = page.getByRole('dialog')
    await field(page, 'dev-code').fill(code)
    await field(page, 'dev-name').fill('端到端测试分析仪')
    await field(page, 'dev-ip').fill('999.1.1.1')
    await page.locator('[data-testid="dev-save"]').click()
    await expect(dlg.getByText('IP 或主机名格式不正确')).toBeVisible()
    await field(page, 'dev-ip').fill('127.0.0.1')
    await page.locator('[data-testid="dev-save"]').click()
    await expect(page.getByText('已保存').first()).toBeVisible()

    await field(page, 'dev-search').fill(code)
    await field(page, 'dev-search').press('Enter')
    const row = page.locator('.el-table__row', { hasText: code })
    await expect(row).toHaveCount(1)

    await row.getByRole('button', { name: '编辑' }).click()
    await field(page, 'dev-name').fill('改名后的分析仪')
    await page.locator('[data-testid="dev-save"]').click()
    await expect(row).toContainText('改名后的分析仪')

    await row.getByRole('button', { name: '删除' }).click()
    await page.locator('.el-message-box').getByRole('button', { name: /确定|OK/ }).click()
    await expect(page.getByText('已删除').first()).toBeVisible()
    await expect(row).toHaveCount(0)
  } finally {
    // 兜底清理（失败时也执行）
    const left = await (await a.get('/devices?q=' + code)).json()
    for (const d of left) await a.del('/devices/' + d.id)
  }
})

test('设备导入：拒绝不支持的文件类型', async ({ page }) => {
  await loginOk(page)
  await page.goto('#/devices')
  await page.locator('[data-testid="dev-import"]').click()
  await page.locator('.el-dialog input[type=file]').first().setInputFiles({ name: 'x.txt', mimeType: 'text/plain', buffer: Buffer.from('a,b') })
  await expect(page.getByText(/文件类型不支持/)).toBeVisible()
})

test('设备导入：CSV 新增一台设备', async ({ page, request, baseURL }) => {
  const code = 'E2E-IMP-' + uid()
  const a = await api(request, baseURL!)
  try {
    await loginOk(page)
    await page.goto('#/devices')
    await page.locator('[data-testid="dev-import"]').click()
    const csv = `device_code,name,protocol\n${code},导入测试,Modbus TCP\n`
    await page.locator('.el-dialog input[type=file]').first().setInputFiles({ name: 'devices.csv', mimeType: 'text/csv', buffer: Buffer.from(csv) })
    await expect(page.getByText(/新增 1/)).toBeVisible({ timeout: 20000 })
    const left = await (await a.get('/devices?q=' + code)).json()
    expect(left.length).toBe(1)
  } finally {
    const left = await (await a.get('/devices?q=' + code)).json()
    for (const d of left) await a.del('/devices/' + d.id)
  }
})
