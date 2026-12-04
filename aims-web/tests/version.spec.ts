import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'

describe('版本号', () => {
  it('package.json / tauri.conf.json / Cargo.toml 一致（自动更新按这个比较）', () => {
    const pkg = JSON.parse(readFileSync('package.json', 'utf8')).version
    const conf = JSON.parse(readFileSync('src-tauri/tauri.conf.json', 'utf8')).version
    const cargo = /^version\s*=\s*"([^"]+)"/m.exec(readFileSync('src-tauri/Cargo.toml', 'utf8'))?.[1]
    expect(conf).toBe(pkg)
    expect(cargo).toBe(pkg)
  })
})
