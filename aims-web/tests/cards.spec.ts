import { describe, it, expect } from 'vitest'
import { labelCells } from '@/directives/cards'

describe('v-cards', () => {
  it('把表头文字抄到每个单元格的 data-label', () => {
    const root = document.createElement('div')
    root.innerHTML = `
      <div class="el-table__header-wrapper"><table><thead><tr><th>编号</th><th>状态</th><th></th></tr></thead></table></div>
      <div class="el-table__body-wrapper"><table><tbody>
        <tr class="el-table__row"><td>A1</td><td>在线</td><td>按钮</td></tr>
        <tr class="el-table__row"><td>A2</td><td>离线</td><td>按钮</td></tr>
        <tr><td colspan="3">展开内容</td></tr>
      </tbody></table></div>`
    expect(labelCells(root)).toBe(6)
    const tds = root.querySelectorAll('tr.el-table__row td') as NodeListOf<HTMLElement>
    expect(tds[1].dataset.label).toBe('状态')
    expect(tds[5].dataset.label).toBe('')
    expect((root.querySelector('td[colspan]') as HTMLElement).dataset.label).toBeUndefined()
  })
})
