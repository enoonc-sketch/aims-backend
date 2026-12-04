/**
 * 运行环境抽象：同一套界面同时跑在三处
 *  - web：FastAPI 托管在 /app/，同源，直接 fetch
 *  - desktop：Tauri 桌面客户端（Windows / macOS / Linux）
 *  - android：Tauri 安卓客户端
 * 客户端里没有"同源"的后端：服务器地址由用户在首次启动时填写（connect 页），请求走 Tauri HTTP 插件
 * （Rust 侧发请求，不受浏览器 CORS 限制，后端不用为客户端开 CORS_ORIGINS）。
 */
export type Platform = 'web' | 'desktop' | 'android'

declare global {
  interface Window { __TAURI_INTERNALS__?: unknown }
}

export const isTauri = typeof window !== 'undefined' && !!window.__TAURI_INTERNALS__
export const platform: Platform = !isTauri ? 'web' : /android/i.test(navigator.userAgent) ? 'android' : 'desktop'
export const isApp = platform !== 'web'
export const isMobile = platform === 'android'

const K_SERVER = 'aims_server_url'
/** 客户端的服务器地址（如 http://192.168.1.20:8000）；web 版恒为空（同源） */
export function serverUrl(): string {
  if (!isApp) return ''
  try { return (localStorage.getItem(K_SERVER) || '').replace(/\/+$/, '') } catch { return '' }
}
export function setServerUrl(v: string | null) {
  try { v ? localStorage.setItem(K_SERVER, v.replace(/\/+$/, '')) : localStorage.removeItem(K_SERVER) } catch { /* 忽略 */ }
}
export const needsServer = () => isApp && !serverUrl()

/** 把用户随手填的地址规整成 http(s)://host:port（去掉 /ui、/app、/api/v1 尾巴） */
export function normalizeServer(input: string): string {
  let u = input.trim().replace(/\/+$/, '')
  if (!/^https?:\/\//i.test(u)) u = 'http://' + u
  return u.replace(/\/(ui|app|api\/v\d+)$/i, '')
}

/** 客户端里用 Tauri HTTP 插件，其余用浏览器 fetch。按需加载，web 构建不打进插件代码 */
let tauriFetch: typeof fetch | null = null
export async function appFetch(input: string, init?: RequestInit): Promise<Response> {
  if (!isTauri) return fetch(input, init)
  if (!tauriFetch) tauriFetch = (await import('@tauri-apps/plugin-http')).fetch as unknown as typeof fetch
  return tauriFetch(input, init)
}

/** 托盘 / 窗口：Rust 侧命令（desktop 才有，其他平台空操作） */
export async function invoke<T = unknown>(cmd: string, args?: Record<string, unknown>): Promise<T | undefined> {
  if (platform !== 'desktop') return undefined
  const { invoke: inv } = await import('@tauri-apps/api/core')
  return inv<T>(cmd, args)
}
export async function listen(event: string, cb: (payload: unknown) => void) {
  if (!isTauri) return () => {}
  const { listen: l } = await import('@tauri-apps/api/event')
  return l(event, e => cb(e.payload))
}
