// 令牌存储：与旧版 frontend.html 使用相同的 localStorage key，新旧界面可共存、互不掉线
const K_ACCESS = 'aims_token'
const K_REFRESH = 'aims_refresh'
const K_MUST = 'aims_must_change_pw'
const K_ENDPOINT = 'aims_api_endpoint'

export interface TokenResponse {
  access_token: string
  refresh_token?: string
  must_change_password?: boolean
}

function get(k: string): string | null {
  try { return localStorage.getItem(k) } catch { return null }
}
function set(k: string, v: string | null) {
  try { v === null ? localStorage.removeItem(k) : localStorage.setItem(k, v) } catch { /* 隐私模式 */ }
}

export const tokens = {
  access: () => get(K_ACCESS),
  refresh: () => get(K_REFRESH),
  mustChangePassword: () => get(K_MUST) === '1',
  setMustChangePassword: (on: boolean) => set(K_MUST, on ? '1' : null),
  store(d: TokenResponse) {
    set(K_ACCESS, d.access_token)
    if (d.refresh_token) set(K_REFRESH, d.refresh_token)
    // 有字段才同步，没有就不动（兼容老后端）
    if (d.must_change_password !== undefined) tokens.setMustChangePassword(!!d.must_change_password)
  },
  clear() {
    set(K_ACCESS, null)
    set(K_REFRESH, null)
    set(K_MUST, null)
  },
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
