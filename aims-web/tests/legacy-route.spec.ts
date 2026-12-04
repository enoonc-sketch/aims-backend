import { describe, it, expect } from 'vitest'
import { legacyRoute } from '@/router/legacy'

// 桌面托盘（app/launcher/main.py）打开的地址必须继续可用
describe('旧版深链接', () => {
  it.each([
    ['#dev/AN-001', { path: '/devices', query: { q: 'AN-001' } }],
    ['#dev/%E6%B0%A7-1', { path: '/devices', query: { q: '氧-1' } }],
    ['#alarm', { path: '/alarms' }],
    ['#sys/advanced', { path: '/system', query: { tab: 'advanced' } }],
    ['#sys/settings', { path: '/system', query: { tab: 'advanced' } }],
    ['#page=dev&device=12', { path: '/devices', query: { device: '12' } }],
    ['#calib', { path: '/calibration' }],
  ])('%s', (hash, want) => { expect(legacyRoute(hash)).toEqual(want) })
  it('新地址不改写', () => { expect(legacyRoute('#/devices')).toBeNull() })
  it('未知页面不改写', () => { expect(legacyRoute('#nope')).toBeNull() })
})
