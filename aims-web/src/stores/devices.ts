import { defineStore } from 'pinia'
import { ref } from 'vue'
import { devicesApi } from '@/api/devices'
import type { Device } from '@/api/types'

/** 设备列表缓存，DevicePicker / 各页面共用，避免每页各拉一次 */
export const useDeviceStore = defineStore('devices', () => {
  const list = ref<Device[]>([])
  const loading = ref(false)
  let loadedAt = 0
  async function load(force = false) {
    if (!force && list.value.length && Date.now() - loadedAt < 30_000) return list.value
    loading.value = true
    try {
      list.value = await devicesApi.list()
      loadedAt = Date.now()
    } finally {
      loading.value = false
    }
    return list.value
  }
  const byId = (id?: number | null) => list.value.find(d => d.id === id)
  return { list, loading, load, byId }
})
