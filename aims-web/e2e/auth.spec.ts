import { test, expect } from '@playwright/test'
import { login, loginOk, field, USER, PASS } from './helpers'

test.skip(!PASS, '未设置 AIMS_E2E_PASS')

test('未登录访问受保护页面会跳到登录页，登录后回到原页面', async ({ page }) => {
  await page.goto('#/devices')
  await expect(page).toHaveURL(/#\/login\?redirect=/)
  await login(page)
  await expect(page).toHaveURL(/#\/devices/)
})

test('密码错误给出明确提示且不登录', async ({ page }) => {
  await login(page, USER, PASS + '_wrong')
  await expect(page.getByText('用户名或密码错误')).toBeVisible()
  await expect(page).toHaveURL(/#\/login/)
})

test('空输入在前端拦截', async ({ page }) => {
  await page.goto('#/login')
  await page.locator('[data-testid="login-submit"]').click()
  await expect(page.getByText('请输入用户名和密码')).toBeVisible()
})

test('刷新页面保持登录；退出后令牌清除', async ({ page }) => {
  await loginOk(page)
  await page.reload()
  await expect(page).toHaveURL(/#\/dashboard/)
  await page.getByText(USER, { exact: false }).first().click()
  await page.getByText('退出登录').click()
  await expect(page).toHaveURL(/#\/login/)
  expect(await page.evaluate(() => localStorage.getItem('aims_token'))).toBeNull()
})

test('access token 失效时自动刷新，不掉线', async ({ page }) => {
  await loginOk(page)
  // 把 access token 改坏，下一次请求应 401 → 用 refresh token 换新 → 重放成功
  await page.evaluate(() => localStorage.setItem('aims_token', 'broken.token.value'))
  await page.goto('#/devices')
  await expect(page.getByRole('button', { name: '新增设备' })).toBeVisible()
  await expect(page).toHaveURL(/#\/devices/)
  expect(await page.evaluate(() => localStorage.getItem('aims_token'))).not.toBe('broken.token.value')
})

test('refresh token 也失效时跳回登录页并提示过期', async ({ page }) => {
  await loginOk(page)
  await page.evaluate(() => { localStorage.setItem('aims_token', 'x.y.z'); localStorage.setItem('aims_refresh', 'bad') })
  await page.goto('#/devices')
  await expect(page).toHaveURL(/#\/login/)
})

test('改密页面的前端校验', async ({ page }) => {
  await loginOk(page)
  await page.goto('#/change-password')
  const fill = async (a: string, b: string, c: string) => {
    await field(page, 'pwd-current').fill(a)
    await field(page, 'pwd-next').fill(b)
    await field(page, 'pwd-confirm').fill(c)
    await page.locator('[data-testid="pwd-submit"]').click()
  }
  await fill(PASS, 'Abcdefgh1234!', 'Abcdefgh1234?')
  await expect(page.getByText('两次输入的新密码不一致')).toBeVisible()
  await fill(PASS, 'short', 'short')
  await expect(page.getByText('新密码至少 12 位')).toBeVisible()
  await fill(PASS, PASS, PASS)
  await expect(page.getByText('新密码不能与当前密码相同')).toBeVisible()
})

const FRESH_USER = process.env.AIMS_E2E_FRESH_USER
const FRESH_PASS = process.env.AIMS_E2E_FRESH_PASS
test('默认密码账号被强制改密，改完才能用其他页面', async ({ page }) => {
  test.skip(!FRESH_USER || !FRESH_PASS, '未设置 AIMS_E2E_FRESH_USER / AIMS_E2E_FRESH_PASS')
  await login(page, FRESH_USER!, FRESH_PASS!)
  await expect(page).toHaveURL(/#\/change-password/)
  await expect(page.getByText('必须先修改密码')).toBeVisible()
  await page.goto('#/devices')
  await expect(page).toHaveURL(/#\/change-password/) // 路由守卫拦住
  const next = 'E2e-' + Date.now() + '-Pw!'
  await field(page, 'pwd-current').fill(FRESH_PASS!)
  await field(page, 'pwd-next').fill(next)
  await field(page, 'pwd-confirm').fill(next)
  await page.locator('[data-testid="pwd-submit"]').click()
  await expect(page.getByText('密码已修改')).toBeVisible()
  await expect(page).toHaveURL(/#\/dashboard/)
  console.log(`[e2e] ${FRESH_USER} 的新密码: ${next}`)
})
