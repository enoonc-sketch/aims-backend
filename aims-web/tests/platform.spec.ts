import { describe, it, expect } from 'vitest'
import { normalizeServer, platform, isApp, needsServer } from '@/platform'

describe('platform', () => {
  it('浏览器（测试环境）里是 web，不需要配置服务器', () => {
    expect(platform).toBe('web')
    expect(isApp).toBe(false)
    expect(needsServer()).toBe(false)
  })
  it.each([
    ['192.168.1.20:8000', 'http://192.168.1.20:8000'],
    ['http://aims.local:8000/', 'http://aims.local:8000'],
    ['http://127.0.0.1:8000/ui', 'http://127.0.0.1:8000'],
    ['https://aims.example.com/app/', 'https://aims.example.com'],
    ['http://h:8000/api/v1', 'http://h:8000'],
  ])('规整服务器地址 %s', (inp, out) => { expect(normalizeServer(inp)).toBe(out) })
})
