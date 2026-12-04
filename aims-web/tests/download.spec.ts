import { describe, it, expect } from 'vitest'
import { toCsv } from '@/api/download'

// jsdom 的 Blob 没有 .text()：用 FileReader 读（真浏览器和 Node 都兼容）
const readText = (b: Blob) => new Promise<string>((ok, err) => {
  const r = new FileReader()
  r.onload = () => ok(String(r.result))
  r.onerror = () => err(r.error)
  r.readAsText(b)
})

describe('toCsv', () => {
  it('转义逗号/引号并阻止公式注入', async () => {
    const s = await readText(toCsv([{ a: '=1+1', b: 'x,"y"' }], [{ key: 'a', label: 'A' }, { key: 'b', label: 'B' }]))
    expect(s).toContain("'=1+1")
    expect(s).toContain('"x,""y"""')
  })
})
