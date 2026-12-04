// 令牌存储
// 1.3 起分两种模式（测试报告 IND-08）：
//  - cookie（网页界面）：访问令牌和刷新令牌在后端下发的 HttpOnly Cookie 里，页面脚本读不到；
//    这里只记"有没有会话"和过期时间，写请求带上可读 Cookie aims_csrf 的值做 CSRF 双提交。
//  - bearer（Tauri 客户端）：沿用 localStorage（客户端 WebView 不加载第三方页面，且 HTTP 插件不共享浏览器 Cookie）。
// 升级时 web 端 localStorage 里残留的旧令牌会被换成 Cookie 后立即删除（见 http.ts migrateLegacyTokens）。
import { isApp } from '@/platform'

const K_ACCESS = 'aims_token'
const K_REFRESH = 'aims_refresh'
const K_MUST = 'aims_must_change_pw'
const K_ENDPOINT = 'aims_api_endpoint'
const K_EXP = 'aims_session_exp'     // 只存访问令牌过期时刻（毫秒），不是秘密
const CSRF_COOKIE = 'aims_csrf'

export type AuthMode = 'cookie' | 'bearer'
let mode: AuthMode = isApp ? 'bearer' : 'cookie'
/** 测试用：切换模式 */
export function setAuthMode(m: AuthMode) { mode = m }
export const authMode = () => mode

export interface TokenResponse {
  access_token: string
  refresh_token?: string | null
  expires_in?: number
  must_change_password?: boolean
}

function get(k: string): string | null {
  try { return localStorage.getItem(k) } catch { return null }
}
function set(k: string, v: string | null) {
  try { v === null ? localStorage.removeItem(k) : localStorage.setItem(k, v) } catch { /* 隐私模式 */ }
}

export function readCookie(name: string): string | null {
  if (typeof document === 'undefined') return null
  const m = document.cookie.split(/;\s*/).find(p => p.startsWith(name + '='))
  return m ? decodeURIComponent(m.slice(name.length + 1)) : null
}
export const csrfToken = () => readCookie(CSRF_COOKIE)

export const tokens = {
  /** bearer 模式的访问令牌；cookie 模式恒为 null（令牌在 HttpOnly Cookie 里） */
  access: () => (mode === 'bearer' ? get(K_ACCESS) : null),
  refresh: () => (mode === 'bearer' ? get(K_REFRESH) : null),
  /** 是否有会话：bearer 看令牌，cookie 看 aims_csrf（与会话 Cookie 同时下发、同时清除） */
  hasSession: () => (mode === 'bearer' ? !!get(K_ACCESS) : !!csrfToken()),
  canRefresh: () => (mode === 'bearer' ? !!get(K_REFRESH) : !!csrfToken()),
  /** 访问令牌过期时刻（毫秒）：cookie 模式由登录 / 刷新响应的 expires_in 记下 */
  expiresAt: (): number | null => {
    if (mode === 'bearer') return jwtExp(get(K_ACCESS))
    const v = Number(get(K_EXP))
    return v > 0 ? v : null
  },
  /** 每次登录 / 刷新换一个值，用来判断"别的页签是不是已经刷新过" */
  generation: () => (mode === 'bearer' ? get(K_ACCESS) : get(K_EXP)),
  mustChangePassword: () => get(K_MUST) === '1',
  setMustChangePassword: (on: boolean) => set(K_MUST, on ? '1' : null),
  store(d: TokenResponse) {
    if (mode === 'bearer') {
      set(K_ACCESS, d.access_token)
      if (d.refresh_token) set(K_REFRESH, d.refresh_token)
    } else {
      // 后端已经把令牌放进 Cookie、响应体里的令牌是空的；保险起见也不落盘
      set(K_ACCESS, null)
      set(K_REFRESH, null)
      if (d.expires_in) set(K_EXP, String(Date.now() + d.expires_in * 1000))
    }
    // 有字段才同步，没有就不动（兼容老后端）
    if (d.must_change_password !== undefined) tokens.setMustChangePassword(!!d.must_change_password)
  },
  clear() {
    set(K_ACCESS, null)
    set(K_REFRESH, null)
    set(K_MUST, null)
    set(K_EXP, null)
  },
  /** 升级前留在 localStorage 里的旧令牌（只在 cookie 模式下迁移用） */
  legacyRefresh: () => (mode === 'cookie' ? get(K_REFRESH) : null),
  dropLegacy() { set(K_ACCESS, null); set(K_REFRESH, null) },
  savedEndpoint: () => get(K_ENDPOINT),
  saveEndpoint: (v: string | null) => set(K_ENDPOINT, v),
}

/** 只读取 exp 用来安排刷新时间，绝不用于信任判断 */
export function jwtExp(token: string | null): number | null {
  if (!token) return null
  try {
    const part = token.split('.')[1].replace(/-/g, '+').replace(/_/g, '/')
    const json = decodeURIComponent(
      atob(part).split('').map(c => '%' + c.charCodeAt(0).toString(16).padStart(2, '0')).join(''),
    )
    const p = JSON.parse(json)
    return p?.exp ? p.exp * 1000 : null
  } catch {
    return null
  }
}
