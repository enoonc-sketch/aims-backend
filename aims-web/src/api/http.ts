import { tokens, csrfToken, authMode, type TokenResponse } from './tokens'
import { netState } from './netState'
import { appFetch, isApp, serverUrl } from '@/platform'

/** 统一错误：对应旧版 aimsFetch 抛出的 httpStatus / retryAfter / message */
export class ApiError extends Error {
  constructor(
    message: string,
    public httpStatus?: number,
    public retryAfter?: number,
    public detail?: unknown,
  ) {
    super(message)
    this.name = 'ApiError'
  }
}

export interface RequestOptions extends Omit<RequestInit, 'body'> {
  body?: unknown          // 对象自动 JSON 序列化；FormData 原样发送
  timeout?: number        // 默认 15s（1.0.14-p1 起）
  raw?: boolean           // 返回 Response 本身（下载文件用）
  _retried?: boolean
}

let endpointFallback = false

function defaultApiBase(): string {
  // 客户端（Tauri）：用户在连接页填的服务器；web：页面所在地址
  if (isApp) return (serverUrl() || 'http://127.0.0.1:8000') + '/api/v1'
  return location.protocol.startsWith('http')
    ? location.origin + '/api/v1'
    : 'http://127.0.0.1:8000/api/v1'
}
export function apiBase(): string {
  if (isApp) return defaultApiBase()
  const saved = tokens.savedEndpoint()
  if (saved && !endpointFallback) return saved.replace(/\/$/, '')
  return defaultApiBase()
}

/** 把 FastAPI 的 detail（字符串 / 422 校验数组 / 对象）转成可读文本 */
export function detailText(d: unknown): string {
  if (d == null) return ''
  if (typeof d === 'string') return d
  if (Array.isArray(d)) {
    return d.map((e: any) => (e?.loc ? e.loc.slice(1).join('.') + ': ' : '') + (e?.msg ?? JSON.stringify(e))).join('; ')
  }
  if (typeof d === 'object' && 'message' in (d as any)) return String((d as any).message)
  return JSON.stringify(d)
}

// ---------------- 刷新令牌：全局只允许一个刷新请求在飞 ----------------
let refreshing: Promise<TokenResponse> | null = null
let refreshTimer: ReturnType<typeof setTimeout> | null = null
type Listener = () => void
const onExpiredListeners: Listener[] = []
const onTokensListeners: Listener[] = []
const onMustChangeListeners: Listener[] = []
/** 后端全局依赖 enforce_password_change 返回 403 + 这个 detail：账号必须先改密码 */
export const onMustChangePassword = (fn: Listener) => onMustChangeListeners.push(fn)
const PWCHANGE_RE = /^password_change_required$/
export const onSessionExpired = (fn: Listener) => onExpiredListeners.push(fn)
export const onTokensChanged = (fn: Listener) => onTokensListeners.push(fn)

/** cookie 模式下每个请求都要带的头：声明走 Cookie 会话；写请求再带 CSRF 双提交值 */
export function authHeaders(method = 'GET'): Record<string, string> {
  if (authMode() !== 'cookie') {
    const t = tokens.access()
    return t ? { Authorization: 'Bearer ' + t } : {}
  }
  const h: Record<string, string> = { 'X-AIMS-Cookie-Auth': '1' }
  const c = csrfToken()
  if (c && !['GET', 'HEAD', 'OPTIONS'].includes(method.toUpperCase())) h['X-CSRF-Token'] = c
  return h
}
/** cookie 模式让浏览器带上 Cookie（保存的端点与页面不同源时也要带） */
export const credentialsMode = (): RequestCredentials => (authMode() === 'cookie' ? 'include' : 'same-origin')

/** 告诉后端"界面当前登录着/已退出"，供桌面托盘显示状态、以当前用户身份确认报警（对应旧版 aimsReportUiState）。
 *  身份只取自令牌本身；失败静默。 */
let reported: string | null = null
export function reportUiState() {
  const key = tokens.hasSession() ? (tokens.generation() || '1') : ''
  if (key === reported) return
  reported = key
  appFetch(apiBase() + '/auth/ui-state', { method: 'POST', headers: key ? authHeaders('POST') : {}, credentials: credentialsMode() })
    .catch(() => undefined)
}

export function storeTokens(d: TokenResponse) {
  tokens.store(d)
  onTokensListeners.forEach(f => f())
  scheduleRefresh()
  reportUiState()
}

export function refreshTokens(staleGen?: string | null): Promise<TokenResponse> {
  // 跨页签协调：别的页签已经换过新令牌（generation 变了），就直接复用，避免单次 refresh token 被判重放
  const cur = tokens.generation()
  if (staleGen && cur && cur !== staleGen) {
    return Promise.resolve({ access_token: tokens.access() ?? '', refresh_token: tokens.refresh() ?? undefined })
  }
  if (!tokens.canRefresh()) return Promise.reject(new ApiError('no refresh token', 401))
  const rt = tokens.refresh()
  if (!refreshing) {
    refreshing = appFetch(apiBase() + '/auth/refresh', {
      method: 'POST',
      credentials: credentialsMode(),
      headers: { 'Content-Type': 'application/json', ...(authMode() === 'cookie' ? authHeaders('POST') : {}) },
      // cookie 模式：刷新令牌在 HttpOnly Cookie 里，请求体为空对象
      body: JSON.stringify(rt ? { refresh_token: rt } : {}),
    })
      .then(async r => {
        if (!r.ok) {
          if (r.status === 401 || r.status === 403) tokens.clear()
          throw new ApiError('session expired', r.status)
        }
        const d = (await r.json()) as TokenResponse
        storeTokens(d)
        return d
      })
      .finally(() => { refreshing = null })
  }
  return refreshing
}

export function scheduleRefresh() {
  if (refreshTimer) clearTimeout(refreshTimer)
  refreshTimer = null
  if (!tokens.hasSession() || !tokens.canRefresh()) return
  const exp = tokens.expiresAt()
  if (!exp) return
  const wait = Math.max(5000, exp - Date.now() - 60_000) // 过期前约 1 分钟刷新
  refreshTimer = setTimeout(() => {
    refreshTokens().catch(() => sessionExpired())
  }, wait)
}

export function cancelRefresh() {
  if (refreshTimer) clearTimeout(refreshTimer)
  refreshTimer = null
}

export function sessionExpired() {
  tokens.clear()
  cancelRefresh()
  reportUiState()
  onExpiredListeners.forEach(f => f())
}

// ---------------- 核心请求 ----------------
export async function request<T = any>(path: string, options: RequestOptions = {}): Promise<T> {
  const { body, timeout = 15000, raw, _retried, headers, ...init } = options
  const controller = new AbortController()
  const timer = setTimeout(() => controller.abort(), timeout)

  const h: Record<string, string> = { ...(headers as Record<string, string>) }
  let payload: BodyInit | undefined
  if (body instanceof FormData || body instanceof Blob) payload = body
  else if (body !== undefined) {
    payload = JSON.stringify(body)
    h['Content-Type'] = 'application/json'
  }
  const method = (init.method ?? 'GET').toUpperCase()
  const gen = tokens.generation()
  const hadToken = tokens.hasSession()
  Object.assign(h, authHeaders(method))

  let resp: Response
  try {
    resp = await appFetch(apiBase() + path, { credentials: credentialsMode(), ...init, headers: h, body: payload, signal: controller.signal })
  } catch (e: any) {
    clearTimeout(timer)
    // 1.0.14-p1：保存的端点连不上时回退到页面所在地址；只自动重试 GET，写请求不重放（避免重复提交）
    if (!endpointFallback && tokens.savedEndpoint() && e?.name !== 'AbortError') {
      endpointFallback = true
      if ((init.method ?? 'GET').toUpperCase() === 'GET') return request<T>(path, options)
    }
    netState.offline = true
    throw new ApiError(e?.name === 'AbortError' ? 'timeout' : 'network error')
  }
  clearTimeout(timer)
  netState.offline = false

  // access token 过期：刷新一次后重放
  if (resp.status === 401 && !_retried && tokens.canRefresh() && !path.startsWith('/auth/')) {
    try {
      await refreshTokens(gen)
    } catch {
      sessionExpired()
      throw new ApiError('session expired', 401)
    }
    return request<T>(path, { ...options, _retried: true })
  }

  if (!resp.ok) {
    let detail: unknown
    try { detail = (await resp.json())?.detail } catch { /* 非 JSON */ }
    const retryAfter = Number(resp.headers.get('Retry-After')) || undefined
    if (resp.status === 401 && hadToken && !path.startsWith('/auth/login')) sessionExpired()
    // CSRF 校验失败（aims_csrf 丢了 / 被篡改）：会话不可再用于写操作，按过期处理重新登录
    if (resp.status === 403 && detail === 'csrf_failed') sessionExpired()
    // 服务端强制改密（例如管理员刚重置了这个账号的密码）：统一跳改密页，而不是每个页面各报一次 403
    if (resp.status === 403 && typeof detail === 'string' && PWCHANGE_RE.test(detail)) {
      tokens.setMustChangePassword(true)
      onMustChangeListeners.forEach(f => f())
    }
    throw new ApiError(detailText(detail) || resp.statusText, resp.status, retryAfter, detail)
  }

  if (raw) return resp as unknown as T
  if (resp.status === 204) return undefined as T
  const ct = resp.headers.get('Content-Type') || ''
  return (ct.includes('application/json') ? resp.json() : resp.text()) as Promise<T>
}

export const http = {
  get: <T = any>(p: string, o?: RequestOptions) => request<T>(p, { ...o, method: 'GET' }),
  post: <T = any>(p: string, body?: unknown, o?: RequestOptions) => request<T>(p, { ...o, method: 'POST', body }),
  put: <T = any>(p: string, body?: unknown, o?: RequestOptions) => request<T>(p, { ...o, method: 'PUT', body }),
  patch: <T = any>(p: string, body?: unknown, o?: RequestOptions) => request<T>(p, { ...o, method: 'PATCH', body }),
  del: <T = any>(p: string, o?: RequestOptions) => request<T>(p, { ...o, method: 'DELETE' }),
  /** 对应旧版 aimsUpload */
  upload: <T = any>(p: string, file: File, extra: Record<string, string> = {}, o?: RequestOptions) => {
    const fd = new FormData()
    fd.append('file', file)
    Object.entries(extra).forEach(([k, v]) => fd.append(k, v))
    return request<T>(p, { timeout: 120_000, ...o, method: 'POST', body: fd })
  },
}

/** 1.3 升级：把 localStorage 里旧版留下的刷新令牌换成 HttpOnly Cookie，然后立刻删掉明文令牌。
 *  换不成（过期 / 已吊销）也删掉，用户重新登录即可。只在网页界面（cookie 模式）执行。 */
export async function migrateLegacyTokens(): Promise<boolean> {
  const rt = tokens.legacyRefresh()
  if (!rt) { tokens.dropLegacy(); return false }
  try {
    const r = await appFetch(apiBase() + '/auth/refresh', {
      method: 'POST',
      credentials: credentialsMode(),
      headers: { 'Content-Type': 'application/json', 'X-AIMS-Cookie-Auth': '1' },
      body: JSON.stringify({ refresh_token: rt }),
    })
    if (!r.ok) return false
    tokens.store((await r.json()) as TokenResponse)
    return true
  } catch {
    return false
  } finally {
    tokens.dropLegacy()
  }
}
