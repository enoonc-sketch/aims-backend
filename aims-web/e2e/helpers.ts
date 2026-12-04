import { expect, type Page, type APIRequestContext } from '@playwright/test'

export const USER = process.env.AIMS_E2E_USER || 'admin'
// 没给密码时，如果后端开着测试模式（TEST_ADMIN_DEFAULT），就用 admin/admin
export const PASS = process.env.AIMS_E2E_PASS || (process.env.AIMS_E2E_TEST_ADMIN === '1' ? 'admin' : '') // secret-scan: allow 测试模式约定口令
export const uid = () => Date.now().toString(36).slice(-6).toUpperCase()

/** 按 data-testid 定位：Element Plus 的 label 不一定和 input 关联，用 label 找不稳 */
export const field = (page: Page, id: string) => page.locator(`[data-testid="${id}"] input, input[data-testid="${id}"]`).first()

export async function login(page: Page, user = USER, pass = PASS) {
  await page.goto('#/login')
  await field(page, 'login-user').fill(user)
  await field(page, 'login-pass').fill(pass)
  await page.locator('[data-testid="login-submit"]').click()
}
export async function loginOk(page: Page) {
  await login(page)
  await expect(page).toHaveURL(/#\/dashboard/)
}

/** 直接调 API 做准备/清理，避免依赖界面 */
export async function api(request: APIRequestContext, baseURL: string) {
  const root = new URL(baseURL).origin + '/api/v1'
  const r = await request.post(root + '/auth/login', { data: { username: USER, password: PASS } })
  expect(r.ok()).toBeTruthy()
  const token = (await r.json()).access_token as string
  const headers = { Authorization: 'Bearer ' + token }
  return {
    get: (p: string) => request.get(root + p, { headers }),
    post: (p: string, data?: unknown) => request.post(root + p, { headers, data }),
    del: (p: string) => request.delete(root + p, { headers }),
  }
}
