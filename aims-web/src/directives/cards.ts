import type { Directive } from 'vue'

/**
 * v-cards：手机（<600px）上把 el-table 显示成卡片列表。
 * 做法：把表头文字抄到每个单元格的 data-label，CSS 在窄屏把每行排成卡片、每格排成"标签：值"。
 * 不改表格本身，所以排序、选择、展开、分页、操作按钮都照常工作。
 * 第一列数据当卡片标题；v-cards="false" 关闭（例如本身就很窄的小表）。
 */
type El = HTMLElement & { __cardsObs?: MutationObserver; __cardsRaf?: number }

export function labelCells(root: HTMLElement): number {
  const ths = root.querySelectorAll<HTMLElement>('.el-table__header-wrapper thead tr:last-child th')
  const labels = Array.from(ths).map(th => (th.textContent || '').trim())
  let n = 0
  root.querySelectorAll<HTMLTableRowElement>('.el-table__body-wrapper tbody > tr.el-table__row').forEach(tr => {
    Array.from(tr.cells).forEach((td, i) => {
      const l = labels[i] ?? ''
      if (td.dataset.label !== l) td.dataset.label = l
      n++
    })
  })
  return n
}

function apply(el: El, on: unknown) {
  if (on === false) {
    el.classList.remove('m-cards')
    el.__cardsObs?.disconnect()
    el.__cardsObs = undefined
    return
  }
  el.classList.add('m-cards')
  const run = () => {
    if (el.__cardsRaf) return
    el.__cardsRaf = requestAnimationFrame(() => { el.__cardsRaf = 0; labelCells(el) })
  }
  if (!el.__cardsObs) {
    el.__cardsObs = new MutationObserver(run)
    el.__cardsObs.observe(el, { childList: true, subtree: true })
  }
  run()
}

export const vCards: Directive<El, boolean | undefined> = {
  mounted: (el, b) => apply(el, b.value),
  updated: (el, b) => apply(el, b.value),
  beforeUnmount: el => { el.__cardsObs?.disconnect(); if (el.__cardsRaf) cancelAnimationFrame(el.__cardsRaf) },
}
