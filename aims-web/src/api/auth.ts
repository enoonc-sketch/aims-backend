import { http } from './http'
import type { TokenResponse } from './tokens'

export interface Me {
  id: number
  username: string
  full_name?: string
  is_superuser: boolean
  roles: string[]
  permissions?: string[]
  must_change_password?: boolean
  /** 允许打开的页面 id（旧版 page-xxx 的 xxx）；null = 不限制（超管 / 未分配角色） */
  pages?: string[] | null
  /** 托盘显示用的权限说明 */
  permission?: string | null
}

export const authApi = {
  login: (username: string, password: string) =>
    http.post<TokenResponse>('/auth/login', { username, password }, { timeout: 15000 }),
  me: () => http.get<Me>('/auth/me'),
  /** 后端是否开着测试默认账号（TEST_ADMIN_DEFAULT）；不返回口令。旧后端没有这个接口时当作关闭 */
  testMode: () => http.get<{ enabled: boolean; username?: string | null; accounts?: { username: string; role: string; name?: string }[] }>('/auth/test-mode', { timeout: 4000 }),
  logout: (refresh_token: string | null) =>
    http.post('/auth/logout', refresh_token ? { refresh_token } : {}).catch(() => undefined),
  changePassword: (current_password: string, new_password: string) =>
    http.post<TokenResponse>('/auth/change-password', { current_password, new_password }, { timeout: 20000 }),
}
