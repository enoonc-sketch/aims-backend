import { defineStore } from 'pinia'
import { computed, ref, watch } from 'vue'
import { i18n, type Lang } from '@/i18n'

export const useAppStore = defineStore('app', () => {
  const lang = ref<Lang>((localStorage.getItem('aims_lang') as Lang) || 'zh')
  watch(lang, v => {
    i18n.global.locale.value = v
    localStorage.setItem('aims_lang', v)
    document.documentElement.lang = v === 'zh' ? 'zh-CN' : 'en'
  }, { immediate: true })
  const collapsed = ref(localStorage.getItem('aims_nav_collapsed') === '1')
  watch(collapsed, v => localStorage.setItem('aims_nav_collapsed', v ? '1' : '0'))

  // 主题：system / light / dark；主色可换（Material You 的"种子色"）
  type ThemeMode = 'system' | 'light' | 'dark'
  const theme = ref<ThemeMode>((localStorage.getItem('aims_theme') as ThemeMode) || 'system')
  const accent = ref(localStorage.getItem('aims_accent') || '#3d6fe0')
  const media = typeof window !== 'undefined' ? window.matchMedia('(prefers-color-scheme: dark)') : null
  const systemDark = ref(!!media?.matches)
  media?.addEventListener('change', e => { systemDark.value = e.matches })
  const dark = computed(() => theme.value === 'dark' || (theme.value === 'system' && systemDark.value))
  watch([dark, accent], ([d, a]) => {
    document.documentElement.classList.toggle('dark', d)
    document.documentElement.style.setProperty('--accent', a)
    localStorage.setItem('aims_accent', a)
  }, { immediate: true })
  watch(theme, v => localStorage.setItem('aims_theme', v))
  // 界面刷新间隔（秒）：系统设置 ui.refresh_interval，后端连不上时用本机保存值（对应旧版 loadSettings）
  const refreshInterval = ref(Number(localStorage.getItem('aims_refresh_interval')) || 30)
  async function loadUiSettings() {
    try {
      const { http } = await import('@/api/http')
      const rows = await http.get<{ key: string; value: string | null }[]>('/system/settings')
      const map = Object.fromEntries(rows.map(r => [r.key, r.value]))
      const iv = Number(map['ui.refresh_interval'])
      if (iv >= 5 && iv <= 3600) { refreshInterval.value = iv; localStorage.setItem('aims_refresh_interval', String(iv)) }
      if (map['ui.api_endpoint']) localStorage.setItem('aims_api_endpoint', map['ui.api_endpoint'])
    } catch { /* 用本机值 */ }
  }
  return { lang, collapsed, theme, accent, dark, refreshInterval, loadUiSettings }
})
