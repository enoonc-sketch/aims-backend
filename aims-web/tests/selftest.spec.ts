import { describe, it, expect, beforeEach, vi } from 'vitest'
import { ENDPOINTS, judge, percentile, stress, healthUrl } from '@/utils/selftest'

const ok = (body: unknown = {}) => new Response(JSON.stringify(body), { status: 200, headers: { 'Content-Type': 'application/json' } })

describe('自检', () => {
  beforeEach(() => { localStorage.clear(); vi.restoreAllMocks() })

  it('判定规则：2xx 通过、>2s 偏慢、403/404 跳过、其余失败', () => {
    expect(judge({ ok: true, ms: 10, msg: '' }).res).toBe('pass')
    expect(judge({ ok: true, ms: 2500, msg: '' }).res).toBe('warn')
    expect(judge({ ok: false, status: 403, ms: 5, msg: 'x' }).res).toBe('skip')
    expect(judge({ ok: false, status: 404, ms: 5, msg: 'x' }).res).toBe('skip')
    expect(judge({ ok: false, status: 500, ms: 5, msg: 'x' }).res).toBe('fail')
    expect(judge({ ok: false, ms: 5, msg: 'timeout' }).res).toBe('fail')
  })

  it('/health 不带 /api/v1 前缀', () => {
    expect(healthUrl('http://h:8000/api/v1')).toBe('http://h:8000/health')
  })

  it('需要参数的接口在没有设备时返回 null（记为跳过，而不是 422 失败）', () => {
    const fns = ENDPOINTS.filter(e => typeof e.path === 'function')
    expect(fns.length).toBeGreaterThan(0)
    for (const e of fns) expect((e.path as any)({})).toBeNull()
    for (const e of fns) expect((e.path as any)({ deviceId: 1, component: 'O2' })).toMatch(/^\//)
  })

  it('只发 GET', async () => {
    const f = vi.spyOn(globalThis, 'fetch').mockResolvedValue(ok())
    await stress(['/a', '/b'], 2, 3, 'T', () => false)
    for (const c of f.mock.calls) expect((c[1] as RequestInit | undefined)?.method ?? 'GET').toBe('GET')
    expect(f).toHaveBeenCalledTimes(4)
  })

  it('压测：429 单独统计、不算错误；500 算错误', async () => {
    let i = 0
    vi.spyOn(globalThis, 'fetch').mockImplementation(async () => {
      i++
      return i % 4 === 0 ? new Response('{}', { status: 429 }) : i % 5 === 0 ? new Response('{}', { status: 500 }) : ok()
    })
    const r = await stress(['/a'], 20, 4, 'T', () => false)
    expect(r.total).toBe(20)
    expect(r.throttled).toBe(5)
    expect(r.errors).toBe(3) // 429: i=4,8,12,16,20；500: i=5,10,15（20 已被 429 占用）
  })

  it('可以中途停止', async () => {
    let stop = false
    const f = vi.spyOn(globalThis, 'fetch').mockImplementation(async () => { stop = true; return ok() })
    await stress(['/a'], 50, 1, 'T', () => stop)
    expect(f.mock.calls.length).toBeLessThan(5)
  })

  it('百分位', () => {
    const a = Array.from({ length: 100 }, (_, i) => i + 1)
    expect(percentile(a, 0.5)).toBe(51)
    expect(percentile(a, 0.95)).toBe(96)
    expect(percentile([], 0.5)).toBe(0)
  })
})
