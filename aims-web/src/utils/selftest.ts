/**
 * 界面自检（对应旧版 系统设置 › 功能测试 stRun）。
 * 只发 GET，不改数据。和旧版相比：
 *  - 默认用当前登录身份；"测试账号"模式的令牌只保存在内存里，不写 localStorage，也不影响当前会话；
 *  - 不再预填 admin/admin；
 *  - 需要参数的接口会自动带上真实参数（取第一台设备、第一个组分），不会因为缺参数返回 422 被误判为失败；
 *  - 压测只给管理员用，并发和轮数都有上限；429（限流）单独统计，不算错误。
 */
import { apiBase, authHeaders, credentialsMode } from '@/api/http'
import { tokens } from '@/api/tokens'
import { appFetch } from '@/platform'

export type Res = 'pass' | 'fail' | 'skip' | 'warn'
export interface Row { cat: string; name: string; res: Res; detail: string; ms?: number }
export interface Endpoint { cat: string; path: string | ((ctx: Ctx) => string | null); admin?: boolean }
export interface Ctx { deviceId?: number; component?: string }

// 与各页面实际调用的接口一致（只取 GET）；admin=true 的仅超管可用，普通账号返回 403 时记为"跳过"
export const ENDPOINTS: Endpoint[] = [
  { cat: 'base', path: '/auth/me' },
  { cat: 'base', path: '/system/settings' },
  { cat: 'base', path: '/system/advanced' },
  { cat: 'dashboard', path: '/dashboard/stats' },
  { cat: 'dashboard', path: '/dashboard/health-overview' },
  { cat: 'devices', path: '/devices?limit=20' },
  { cat: 'devices', path: c => (c.deviceId ? `/devices/${c.deviceId}/components` : null) },
  { cat: 'comm', path: '/gateways?limit=20' },
  { cat: 'comm', path: '/communication/sync-status' },
  { cat: 'alarms', path: '/alarms?limit=20' },
  { cat: 'alarms', path: '/alarms/stats' },
  { cat: 'alarms', path: '/alarms/rules' },
  { cat: 'alarms', path: '/alarms/shelves' },
  { cat: 'alarms', path: '/maintenance/windows?include_ended=true&limit=20' },
  { cat: 'data', path: '/measurements/imports?limit=10' },
  { cat: 'data', path: '/measurements/history?limit=10' },
  { cat: 'data', path: c => (c.deviceId ? `/measurements/components?device_id=${c.deviceId}` : null) },
  { cat: 'data', path: c => (c.deviceId && c.component ? `/measurements/trend?device_id=${c.deviceId}&components=${encodeURIComponent(c.component)}&hours=24&limit=100` : null) },
  { cat: 'analysis', path: '/analysis/datasets' },
  { cat: 'ai', path: '/ai/models' },
  { cat: 'ai', path: '/ai/cores' },
  { cat: 'ai', path: '/ai/devices/facets' },
  { cat: 'ai', path: '/ai/feedback/pending' },
  { cat: 'ai', path: c => (c.component ? `/ai/feedback/stats?component_name=${encodeURIComponent(c.component)}` : null) },
  { cat: 'ai', path: c => (c.deviceId ? `/ai/health/${c.deviceId}` : null) },
  { cat: 'knowledge', path: '/knowledge/documents?limit=10' },
  { cat: 'templates', path: '/templates/categories' },
  { cat: 'templates', path: '/templates?limit=10' },
  { cat: 'maintenance', path: '/maintenance/work-orders?limit=10' },
  { cat: 'maintenance', path: '/maintenance/spare-parts?limit=10' },
  { cat: 'maintenance', path: '/maintenance/sop' },
  { cat: 'assets', path: '/assets?limit=10' },
  { cat: 'lab', path: '/lab/samples?limit=10' },
  { cat: 'lab', path: '/lab/certifications?latest=true' },
  { cat: 'lab', path: c => (c.deviceId && c.component ? `/lab/data-coverage?device_id=${c.deviceId}&component_name=${encodeURIComponent(c.component)}` : null) },
  { cat: 'calibration', path: '/calibration/due' },
  { cat: 'calibration', path: '/calibration/?limit=10' },
  { cat: 'external', path: '/external/sources' },
  { cat: 'external', path: '/external/gaps?limit=10' },
  { cat: 'system', path: '/system/components' },
  { cat: 'system', path: '/system/users', admin: true },
  { cat: 'system', path: '/system/roles', admin: true },
  { cat: 'system', path: '/system/audit-logs?limit=5', admin: true },
  { cat: 'system', path: '/system/network', admin: true },
]

export interface Timed { ok: boolean; status?: number; ms: number; msg: string; json?: unknown }

const now = () => (typeof performance !== 'undefined' ? performance.now() : Date.now())

/** 单次 GET 计时。token 为空时用当前会话令牌；不走 http.ts 的自动刷新/跳登录，避免测试影响页面状态。 */
export async function timedGet(path: string, token: string | null, timeout = 15000, base = apiBase()): Promise<Timed> {
  const t0 = now()
  const ctl = new AbortController()
  const timer = setTimeout(() => ctl.abort(), timeout)
  const tok = token ?? tokens.access()
  try {
    const r = await appFetch(base + path, { headers: tok ? { Authorization: 'Bearer ' + tok } : authHeaders('GET'), credentials: tok ? 'omit' : credentialsMode(), signal: ctl.signal, cache: 'no-store' })
    const ms = Math.round(now() - t0)
    let json: unknown
    try { json = await r.json() } catch { /* 非 JSON */ }
    const detail = (json as any)?.detail
    return { ok: r.ok, status: r.status, ms, msg: r.ok ? '' : (typeof detail === 'string' ? detail : 'HTTP ' + r.status), json }
  } catch (e: any) {
    return { ok: false, ms: Math.round(now() - t0), msg: e?.name === 'AbortError' ? 'timeout' : e?.message || String(e) }
  } finally {
    clearTimeout(timer)
  }
}

/** /health 在 /api/v1 之外 */
export const healthUrl = (base = apiBase()) => base.replace(/\/api\/v\d+$/, '') + '/health'

/** 把一次接口结果判成 通过/跳过/失败：403、404 记为跳过（权限或功能未开启），其余非 2xx 记为失败 */
export function judge(r: Timed, slowMs = 2000): { res: Res; detail: string } {
  if (r.ok) return { res: r.ms > slowMs ? 'warn' : 'pass', detail: r.ms + ' ms' }
  if (r.status === 403 || r.status === 404) return { res: 'skip', detail: `${r.status} ${r.msg}` }
  return { res: 'fail', detail: `${r.status ?? ''} ${r.msg}`.trim() }
}

export function percentile(sorted: number[], p: number): number {
  if (!sorted.length) return 0
  return sorted[Math.min(sorted.length - 1, Math.floor(sorted.length * p))]
}

export interface StressResult { total: number; errors: number; throttled: number; secs: number; p50: number; p95: number; p99: number; rps: number; errRate: number }

/** 并发压测：conc 个 worker 轮流取队列；429 单独计数，不算错误 */
export async function stress(paths: string[], rounds: number, conc: number, token: string | null, shouldStop: () => boolean, onProgress?: (done: number, total: number) => void): Promise<StressResult> {
  const queue: string[] = []
  for (let k = 0; k < rounds; k++) queue.push(...paths)
  const total = queue.length
  const lat: number[] = []
  let errors = 0, throttled = 0, done = 0
  const t0 = Date.now()
  async function worker() {
    while (queue.length && !shouldStop()) {
      const p = queue.shift()!
      const r = await timedGet(p, token)
      done++
      lat.push(r.ms)
      if (r.status === 429) throttled++
      else if (!r.ok && r.status !== 403 && r.status !== 404) errors++
      if (done % 10 === 0) onProgress?.(done, total)
    }
  }
  await Promise.all(Array.from({ length: Math.max(1, conc) }, worker))
  lat.sort((a, b) => a - b)
  const secs = (Date.now() - t0) / 1000 || 0.001
  const n = lat.length - throttled || 1
  return { total: lat.length, errors, throttled, secs, p50: percentile(lat, 0.5), p95: percentile(lat, 0.95), p99: percentile(lat, 0.99), rps: lat.length / secs, errRate: errors / n }
}
