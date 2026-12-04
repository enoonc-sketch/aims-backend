/** 组件级单元测试（测试报告 IND 维护性：视图/组件 0% 覆盖）——先覆盖通用组件里有逻辑的部分 */
import { describe, it, expect } from 'vitest'
import { mount } from '@vue/test-utils'
import { createPinia } from 'pinia'
import ElementPlus from 'element-plus'
import { i18n } from '@/i18n'
import StatusTag from '@/components/StatusTag.vue'
import FileImport from '@/components/FileImport.vue'

const global = { plugins: [createPinia(), i18n, ElementPlus] }

describe('StatusTag', () => {
  it.each([['online', 'success'], ['fault', 'danger'], ['warning', 'warning'], ['whatever', 'info']])('%s → %s', (status, type) => {
    const w = mount(StatusTag, { props: { status }, global })
    expect(w.find('.el-tag').classes()).toContain('el-tag--' + type)
  })
  it('未知状态原样显示', () => {
    expect(mount(StatusTag, { props: { status: 'xyz' }, global }).text()).toBe('xyz')
  })
})

describe('FileImport 预检', () => {
  const pick = async (w: any, file: File) => (w.vm as any).onPick({ raw: file, name: file.name })
  it('拒绝不支持的类型，不调用上传', async () => {
    let called = 0
    const w = mount(FileImport, { props: { upload: async () => { called++; return {} as any } }, global })
    await pick(w, new File(['a'], 'x.txt'))
    expect(called).toBe(0)
    expect(w.text()).toMatch(/不支持|Unsupported/)
  })
  it('拒绝空文件和超限文件', async () => {
    let called = 0
    const w = mount(FileImport, { props: { upload: async () => { called++; return {} as any }, maxMb: 1 }, global })
    await pick(w, new File([], 'e.csv'))
    expect(w.text()).toMatch(/空|empty/i)
    await pick(w, new File([new Uint8Array(2 * 1024 * 1024)], 'big.csv'))
    expect(w.text()).toMatch(/1 MB/)
    expect(called).toBe(0)
  })
  it('合法文件调用上传并显示结果', async () => {
    const w = mount(FileImport, {
      props: { upload: async () => ({ file_name: 'ok.csv', row_count: 3, inserted: 2, updated: 1, skipped: 0, status: 'done', warnings: [], columns_detected: { device_code: '编号' } }) },
      global,
    })
    await pick(w, new File(['a,b\n1,2'], 'ok.csv'))
    await new Promise(r => setTimeout(r, 0))
    await w.vm.$nextTick()
    expect(w.text()).toContain('ok.csv')
    expect(w.emitted('done')).toBeTruthy()
  })
})
