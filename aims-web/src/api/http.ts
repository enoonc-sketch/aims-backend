import { tokens, jwtExp, type TokenResponse } from './tokens'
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

/** 告诉后端"界面当前登录着/已退出"，供桌面托盘显示状态、以当前用户身份确认报警（对应旧版 aimsReportUiState）。
 *  身份只取自令牌本身；失败静默。 */
let reported: string | null = null
export function reportUiState() {
  const tok = tokens.access() || ''
  if (tok === reported) return
  reported = tok
  appFetch(apiBase() + '/auth/ui-state', { method: 'POST', headers: tok ? { Authorization: 'Bearer ' + tok } : {} }).catch(() => undefined)
}

export function storeTokens(d: TokenResponse) {
  tokens.store(d)
  onTokensListeners.forEach(f => f())
  scheduleRefresh()
  reportUiState()
}

export function refreshTokens(staleAccess?: string | null): Promise<TokenResponse> {
  // 跨页签协调：别的页签已经换过新令牌，就直接复用，避免单次 refresh token 被判重放
  const cur = tokens.access()
  if (staleAccess && cur && cur !== staleAccess) {
    return Promise.resolve({ access_token: cur, refresh_token: tokens.refresh() ?? undefined })
  }
  const rt = tokens.refresh()
  if (!rt) return Promise.reject(new ApiError('no refresh token', 401))
  if (!refreshing) {
    refreshing = appFetch(apiBase() + '/auth/refresh', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ refresh_token: rt }),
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
  if (!tokens.access() || !tokens.refresh()) return
  const exp = jwtExp(tokens.access())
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
  const token = tokens.access()
  const hadToken = !!token
  if (token) h['Authorization'] = 'Bearer ' + token

  let resp: Response
  try {
    resp = await appFetch(apiBase() + path, { ...init, headers: h, body: payload, signal: controller.signal })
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
  if (resp.status === 401 && !_retried && tokens.refresh() && !path.startsWith('/auth/')) {
    try {
      await refreshTokens(token)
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
