import { describe, it, expect } from 'vitest'
import zh from '@/i18n/zh'
import en from '@/i18n/en'

// 取代旧版 tests/test_frontend_i18n.py：中英文案 key 必须一一对应
function keys(o: Record<string, unknown>, p = ''): string[] {
  return Object.entries(o).flatMap(([k, v]) => (v && typeof v === 'object' && !Array.isArray(v) ? keys(v as Record<string, unknown>, p + k + '.') : [p + k]))
}
describe('i18n', () => {
  it('中英 key 一致', () => {
    const a = new Set(keys(zh)), b = new Set(keys(en))
    expect([...a].filter(k => !b.has(k))).toEqual([])
    expect([...b].filter(k => !a.has(k))).toEqual([])
  })
  it('没有空文案', () => {
    const empty = keys(zh).filter(k => k.split('.').reduce((o: any, x) => o?.[x], zh) === '')
    expect(empty).toEqual([])
  })
})
