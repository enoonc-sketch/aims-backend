import { describe, it, expect, beforeEach, vi } from 'vitest'
import { request, refreshTokens, migrateLegacyTokens, storeTokens } from '@/api/http'
import { tokens, setAuthMode } from '@/api/tokens'

const json = (status: number, body: unknown) =>
  new Response(JSON.stringify(body), { status, headers: { 'Content-Type': 'application/json' } })
function clearCookies() {
  document.cookie.split(';').forEach(c => { const n = c.split('=')[0].trim(); if (n) document.cookie = n + '=; Max-Age=0; path=/' })
}
const hdr = (c: any) => (c[1] as any).headers as Record<string, string>

describe('cookie 模式（网页界面，IND-08）', () => {
  beforeEach(() => { localStorage.clear(); clearCookies(); vi.restoreAllMocks(); setAuthMode('cookie') })

  it('登录后令牌不落 localStorage，只记过期时间', () => {
    storeTokens({ access_token: 'SHOULD-NOT-BE-STORED', refresh_token: 'R', expires_in: 900 })
    expect(localStorage.getItem('aims_token')).toBeNull()
    expect(localStorage.getItem('aims_refresh')).toBeNull()
    expect(Number(localStorage.getItem('aims_session_exp'))).toBeGreaterThan(Date.now())
    expect(tokens.access()).toBeNull()
  })

  it('请求带 Cookie、不带 Authorization；写请求带 CSRF 双提交头', async () => {
    document.cookie = 'aims_csrf=C1; path=/'
    const f = vi.spyOn(globalThis, 'fetch').mockImplementation(() => Promise.resolve(json(200, {})))
    await request('/devices')
    await request('/devices', { method: 'POST', body: {} })
    expect((f.mock.calls[0][1] as any).credentials).toBe('include')
    expect(hdr(f.mock.calls[0]).Authorization).toBeUndefined()
    expect(hdr(f.mock.calls[0])['X-CSRF-Token']).toBeUndefined()
    expect(hdr(f.mock.calls[1])['X-CSRF-Token']).toBe('C1')
    expect(hdr(f.mock.calls[1])['X-AIMS-Cookie-Auth']).toBe('1')
  })

  it('401 时用 Cookie 刷新（请求体不带令牌）后重放', async () => {
    document.cookie = 'aims_csrf=C1; path=/'
    let n = 0
    const f = vi.spyOn(globalThis, 'fetch').mockImplementation(async (url: any) => {
      const u = String(url)
      if (u.endsWith('/auth/refresh')) return json(200, { access_token: '', refresh_token: null, expires_in: 900 })
      if (u.endsWith('/auth/ui-state')) return new Response(null, { status: 204 })
      return ++n === 1 ? json(401, {}) : json(200, { ok: 1 })
    })
    expect(await request('/devices')).toEqual({ ok: 1 })
    const rc = f.mock.calls.find(c => String(c[0]).endsWith('/auth/refresh'))!
    expect(JSON.parse((rc[1] as any).body)).toEqual({})
    expect(hdr(rc)['X-CSRF-Token']).toBe('C1')
  })

  it('没有会话 Cookie 时不尝试刷新', async () => {
    await expect(refreshTokens()).rejects.toMatchObject({ httpStatus: 401 })
  })

  it('403 csrf_failed 按会话过期处理', async () => {
    document.cookie = 'aims_csrf=C1; path=/'
    localStorage.setItem('aims_session_exp', String(Date.now() + 1e6))
    vi.spyOn(globalThis, 'fetch').mockResolvedValue(json(403, { detail: 'csrf_failed' }))
    await expect(request('/x', { method: 'POST', body: {} })).rejects.toMatchObject({ httpStatus: 403 })
    expect(localStorage.getItem('aims_session_exp')).toBeNull()
  })

  it('升级迁移：旧 localStorage 令牌换成 Cookie 后立刻删除；失败也删除', async () => {
    localStorage.setItem('aims_token', 'OLD'); localStorage.setItem('aims_refresh', 'OLD-R')
    const f = vi.spyOn(globalThis, 'fetch').mockResolvedValue(json(200, { access_token: '', expires_in: 900 }))
    expect(await migrateLegacyTokens()).toBe(true)
    expect(JSON.parse((f.mock.calls[0][1] as any).body)).toEqual({ refresh_token: 'OLD-R' })
    expect(hdr(f.mock.calls[0])['X-AIMS-Cookie-Auth']).toBe('1')
    expect(localStorage.getItem('aims_token')).toBeNull()
    expect(localStorage.getItem('aims_refresh')).toBeNull()
    localStorage.setItem('aims_refresh', 'BAD')
    vi.spyOn(globalThis, 'fetch').mockResolvedValue(json(401, {}))
    expect(await migrateLegacyTokens()).toBe(false)
    expect(localStorage.getItem('aims_refresh')).toBeNull()
  })

  it('源码里网页界面不再把令牌写进 localStorage', async () => {
    const { readFileSync } = await import('node:fs')
    const { join } = await import('node:path')
    const src = readFileSync(join(process.cwd(), 'src/api/tokens.ts'), 'utf8')
    expect(src).toMatch(/mode === 'bearer'[\s\S]*set\(K_ACCESS, d\.access_token\)/)
  })
})
