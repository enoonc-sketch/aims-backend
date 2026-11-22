import { describe, it, expect, beforeEach, vi } from 'vitest'
import { request, ApiError, detailText } from '@/api/http'
import { tokens, setAuthMode } from '@/api/tokens'

function jsonResp(status: number, body: unknown) {
  return new Response(JSON.stringify(body), { status, headers: { 'Content-Type': 'application/json' } })
}

describe('http（bearer 模式：Tauri 客户端）', () => {
  beforeEach(() => { localStorage.clear(); vi.restoreAllMocks(); setAuthMode('bearer') })

  it('带上 Bearer 令牌', async () => {
    tokens.store({ access_token: 'A1' })
    const f = vi.spyOn(globalThis, 'fetch').mockResolvedValue(jsonResp(200, { ok: 1 }))
    await request('/x')
    expect((f.mock.calls[0][1] as any).headers.Authorization).toBe('Bearer A1')
  })

  it('401 时刷新一次令牌后重放', async () => {
    tokens.store({ access_token: 'old', refresh_token: 'R' })
    let deviceCalls = 0
    // 按 URL 路由：刷新成功后还会顺带上报 /auth/ui-state（托盘状态），调用顺序不固定
    const f = vi.spyOn(globalThis, 'fetch').mockImplementation(async (url: any) => {
      const u = String(url)
      if (u.endsWith('/auth/refresh')) return jsonResp(200, { access_token: 'new', refresh_token: 'R2' })
      if (u.endsWith('/auth/ui-state')) return new Response(null, { status: 204 })
      deviceCalls++
      return deviceCalls === 1 ? jsonResp(401, { detail: 'expired' }) : jsonResp(200, { ok: 1 })
    })
    const r = await request('/devices')
    expect(r).toEqual({ ok: 1 })
    expect(tokens.access()).toBe('new')
    const replay = f.mock.calls.filter(c => String(c[0]).endsWith('/devices'))[1]
    expect((replay[1] as any).headers.Authorization).toBe('Bearer new')
  })

  it('429 带 retryAfter', async () => {
    vi.spyOn(globalThis, 'fetch').mockResolvedValue(
      new Response(JSON.stringify({ detail: 'locked' }), { status: 429, headers: { 'Retry-After': '60', 'Content-Type': 'application/json' } }))
    await expect(request('/auth/login', { method: 'POST' })).rejects.toMatchObject({ httpStatus: 429, retryAfter: 60 })
  })

  it('422 校验信息可读', () => {
    expect(detailText([{ loc: ['body', 'password'], msg: 'too short' }])).toBe('password: too short')
  })

  it('403 password_change_required 触发改密事件', async () => {
    const { onMustChangePassword } = await import('@/api/http')
    let hit = 0
    onMustChangePassword(() => hit++)
    tokens.store({ access_token: 'A' })
    vi.spyOn(globalThis, 'fetch').mockResolvedValue(jsonResp(403, { detail: 'password_change_required' }))
    await expect(request('/devices')).rejects.toMatchObject({ httpStatus: 403 })
    expect(hit).toBe(1)
    expect(tokens.mustChangePassword()).toBe(true)
  })

  it('ApiError 类型', () => { expect(new ApiError('x', 500)).toBeInstanceOf(Error) })
})
