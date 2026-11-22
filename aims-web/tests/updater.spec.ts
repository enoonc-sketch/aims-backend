import { describe, it, expect } from 'vitest'
import { newer, checkForUpdate } from '@/platform/updater'

describe('updater', () => {
  it.each([
    ['1.2.1', '1.2.0', true], ['1.10.0', '1.9.9', true], ['2.0.0', '1.99.99', true],
    ['1.2.0', '1.2.0', false], ['1.2.0', '1.2.1', false], ['v1.3.0', '1.2.9', true], ['1.3.0-beta', '1.2.9', true],
  ])('%s > %s = %s', (a, b, want) => { expect(newer(a, b)).toBe(want) })
  it('Web 版不检查更新', async () => { expect(await checkForUpdate()).toBeNull() })
})
