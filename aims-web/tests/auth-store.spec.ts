import { describe, it, expect, beforeEach } from 'vitest'
import { setActivePinia, createPinia } from 'pinia'
import { useAuthStore } from '@/stores/auth'

describe('auth store 权限', () => {
  beforeEach(() => { localStorage.clear(); setActivePinia(createPinia()) })
  const me = (o: Record<string, unknown>) => ({ id: 1, username: 'u', is_superuser: false, roles: [], ...o }) as any

  it('pages 为 null 时不限制页面', () => {
    const a = useAuthStore(); a.user = me({ pages: null })
    expect(a.canSeePage('dev')).toBe(true)
  })
  it('按 pages 限制登记过的页面；标定、系统设置不受页面权限限制', () => {
    const a = useAuthStore(); a.user = me({ pages: ['dash', 'alarm'] })
    expect(a.canSeePage('dash')).toBe(true)
    expect(a.canSeePage('dev')).toBe(false)
    expect(a.canSeePage('calib')).toBe(true)
    expect(a.canSeePage('sys')).toBe(true)
  })
  it('角色判断与旧版 aimsCan* 一致', () => {
    const a = useAuthStore(); a.user = me({ roles: ['operator'] })
    expect(a.can.ack()).toBe(true)
    expect(a.can.resolve()).toBe(false)
    expect(a.can.calibrate()).toBe(false)
    a.user = me({ roles: ['maintainer'] })
    expect(a.can.resolve()).toBe(true)
    expect(a.can.deleteData()).toBe(false)
    a.user = me({ is_superuser: true })
    expect(a.can.deleteData()).toBe(true)
  })
})
