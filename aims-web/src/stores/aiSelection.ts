import { defineStore } from 'pinia'
import { ref, watch } from 'vue'

/** AI / 数据 / 实验室页面共享的"当前设备 + 组分"（替代旧版 aiSelect / aiSyncMenus 全局变量） */
export const useSelectionStore = defineStore('selection', () => {
  const deviceId = ref<number | null>(Number(sessionStorage.getItem('aims_sel_dev')) || null)
  const component = ref<string>(sessionStorage.getItem('aims_sel_comp') || '')
  watch(deviceId, (v, old) => {
    sessionStorage.setItem('aims_sel_dev', v ? String(v) : '')
    if (old !== undefined && v !== old) component.value = ''
  })
  watch(component, v => sessionStorage.setItem('aims_sel_comp', v || ''))
  return { deviceId, component }
})
